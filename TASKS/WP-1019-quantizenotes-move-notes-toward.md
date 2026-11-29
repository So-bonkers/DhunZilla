---
id: WP-1019
title: quantizeNotes() - move the notes of a plain list toward a tick grid by a strength percentage
phase: C
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/QuantizeNotes.h, src/core/QuantizeNotes.cpp, src/core/CMakeLists.txt, tests/src/core/QuantizeNotesTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3, row "Sing/hum → instrument": the transcribed pitch track has to come in with a
*quantize-strength slider* - a human performance is moved **part of the way** onto the grid, not all the way, or it
loses its feel. §3's "groove transplant" row needs the same math (move a note a percentage of the distance to a grid
line). Nothing in LMMS does that: the piano roll's `PianoRoll::quantizeNotes()` (`src/gui/editors/PianoRoll.cpp`)
always snaps 100 % onto the grid, it needs a GUI clip, and it rebuilds the clip's note vector
(`removeNote` + `addNote`), which can reorder the notes. This package is only the math: one pure function over a
plain vector of notes, no engine, no clip, no GUI. A later package calls it from the sing/hum path and from a
command-layer op.

Existing code (read it first; do not change it, and do not call it either - write the integer rule stated below
yourself):
- `TimePos::quantize()` (`src/core/TimePos.cpp`) - LMMS's own snap: the nearest-line rule, which is what rule 1 below
  states; `TimePos::ticksPerBar()` is 192 ticks. Do not change it, and do not call it: it takes a **bar** count as a
  `float` and works in `TimePos` objects, while this function takes ticks and stays in integers - implement the
  integer rule below rather than calling it.
- `Note::quantized()` / `Note::quantizePos()` / `Note::quantizeLength()` (`src/core/Note.cpp`) - what the piano roll
  uses. Measured on this base: for **negative** tick values it disagrees with `TimePos::quantize` (931 of 4505
  (tick, grid) pairs in -300..600 for the grids 1, 3, 8, 48, 192 - e.g. tick -299 with a grid of 3 gives -297 where
  the nearest line is -300). Do not copy that; it is why the rule below is stated in integers.
- Measured on this base: the integer rule stated below is exactly `TimePos::quantize` - 0 mismatches of 12607
  (tick, grid) pairs for ticks -600..1200 and the grids 3, 6, 12, 24, 48, 96, 192.
- `loadStemBundle()` in `include/StemBundle.h` - the `QString* error = nullptr` out-parameter style this package
  copies (set on failure, left unchanged on success).
- `include/StemBundle.h` / `src/core/AudioAnalysis.cpp` - the file style to follow (GPL header, `namespace lmms`,
  tabs).

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/QuantizeNotes.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_QUANTIZE_NOTES_H`, GPL header like `include/StemBundle.h`. `<optional>`, `<vector>`, `<QString>` and
  `"lmms_export.h"` are what it needs to declare this.
- `src/core/QuantizeNotes.cpp` (new) - the implementation. No engine header, no GUI header, nothing printed.
- `src/core/CMakeLists.txt` - ONE added line `	core/QuantizeNotes.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is). Add nothing else, change nothing else.
- `tests/src/core/QuantizeNotesTest.cpp` (new) - QtTest class `QuantizeNotesTest`, `QTEST_GUILESS_MAIN( QuantizeNotesTest )`.
  The function needs no engine, so no `Engine::init` is needed anywhere in this test.
- `tests/CMakeLists.txt` - ONE added line `	src/core/QuantizeNotesTest.cpp`, in that list's existing sorted position.
(+ `TASKS/WP-1019-quantizenotes-move-notes-toward.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct NoteInTicks
{
	int position = 0;    // tick of the note's start, may be negative
	int length = 0;      // length in ticks
	int key = 0;         // key number
	int volume = 0;      // volume in percent

	bool operator==(const NoteInTicks& other) const = default;
};

LMMS_EXPORT std::optional<std::vector<NoteInTicks>> quantizeNotes(
	const std::vector<NoteInTicks>& notes,
	int gridTicks,
	int strength,
	bool quantizeLength = false,
	QString* error = nullptr);

}
```
Both defaults are part of the contract: `quantizeNotes(notes, 48, 50)` is a call without the last two arguments.
`key` and `volume` are never interpreted - they are carried through unchanged.

### Valid arguments, checked in this exact order, before a single note is looked at
1. `gridTicks` must be at least 1: `gridTicks < 1` is rejected. Every value `>= 1` is accepted, including a grid of
   1 (every tick is then on the grid) and a grid larger than one bar (`TimePos::ticksPerBar()` is 192, so 384 is a
   legal two-bar grid).
2. `strength` must be between 0 and 100 inclusive: `strength < 0 || strength > 100` is rejected. 0 and 100 are valid.
A rejected call returns `std::nullopt`, sets `*error` (when `error` is not null - `nullptr` is allowed and must not
crash) to exactly
- `"grid must be at least 1 tick"` for rule 1, and
- `"strength must be between 0 and 100"` for rule 2,
and changes nothing: the caller's `notes` is left exactly as it was. When both the grid and the strength are invalid,
the grid message is the one reported. On success `*error` is left unchanged.

### The rule, for every note in the same order it was given
1. **The grid line nearest the note's start.** Take `low = floor(position / gridTicks) * gridTicks` - the multiple of
   `gridTicks` that is at or below `position`, using division that rounds toward negative infinity (not C++'s `/`,
   which rounds toward zero: `-50 / 48` is `-2`, so `low` is `-96`), and `offset = position - low`
   (`0 <= offset < gridTicks` whatever the sign of `position`). The nearest line is
   - `low` when `2 * offset < gridTicks`, and
   - `low + gridTicks` when `2 * offset >= gridTicks`.
   So a tick exactly halfway between two lines moves to the **larger** line (toward positive infinity): with a grid
   of 48, 24 goes to 48, 72 goes to 96, and -24 goes to 0. This is exactly `TimePos::quantize`'s rule.
2. **The move is scaled by the strength.** Let `move = line - position` (negative when the note moves left). The
   note's start becomes `position + round_half_up(move * strength / 100)`, where `round_half_up` divides in
   integers and rounds a remainder of exactly one half **up** (toward positive infinity, also for a negative
   `move` - never away from zero): `floor((move * strength + 50) / 100)`. `move * strength` is computed in 64 bit
   (`qint64`), never in 32 bit. Consequences, all of them measured: strength 0 never moves a note (apart from the
   clamps in rules 3 and 4); strength 100 puts it exactly on the line; a note never overshoots its line - the result
   stays between the original position and that line.
   Worked examples, with the move spelled out:
   - `51`, grid 48, strength 25 gives `50`: the move is **-3**, and -3 at 25 % is **-0.75, which rounds to -1**.
   - `37`, grid 16, strength 50 gives `35`: the move is **-5**, half of it is **-2.5, which rounds up to -2** (not
     to -3 - a half never rounds away from zero), so 37 - 2 = 35.
   - `50`, grid 48, strength 50 gives `49` (a move of -2, half of it = -1), `50` at strength 33 gives `49` (-0.66
     rounds to -1), and `47` at strength 50 gives `48` (a move of +1, half a tick, rounds up to +1).
   - `100`, grid 48, strength 99 gives `96` (-4 at 99 % = -3.96, onto the line), `100` at strength 1 gives `100`
     (-0.04: nothing moves).
3. **Never below 0.** After rule 2, a result position below 0 becomes 0 - the note cannot start before the start of
   the song. A note whose own position is already negative is not an error: it follows rule 1 and rule 2 and then
   lands on 0 (with a grid of 48, `-50` goes to `-48` at strength 100 and therefore to 0).
4. **The length** is left exactly as given when `quantizeLength` is false - including a length of 0. When it is
   true, rules 1 and 2 are applied to `length` in the same way (with `move = lengthLine - length`), and the result
   is never below 1: a length that would land on 0 becomes **1**, and that includes a note whose length was already
   0 (with a grid of 48 and `quantizeLength` true, a length of 3 becomes 1 at strength 100 and a length of 0 becomes
   1 even at strength 0, where nothing else moves).
   The length is quantized on its own, never derived from the note's end tick: `(position 23, length 50)` with a grid
   of 48 and `quantizeLength` true gives `(0, 48)` at strength 100 and `(12, 49)` at strength 50.
   Rule 2's rounding and its 64-bit product hold for the length too: length 37, grid 16, strength 50 gives 35;
   length 150000000, grid 100000000, strength 50 gives 175000000.
5. **Nothing else happens.** `result[i]` is the quantization of `notes[i]`: no note is dropped, merged or
   duplicated, and the input order is kept exactly - even when the input is not sorted by position and even when
   several notes share the same position, length and key. The input vector is only read.
6. An empty `notes` is not an error: it gives an empty result, and the argument checks above still apply to it.
7. The function is pure: no engine, no `Song`, no `Note`/`MidiClip`, no global state, no file access, no printing or
   logging (`qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `cout`, `cerr`, `clog`, `printf`,
   `puts`, `stdout`, ... - code only: naming one in a comment is fine). Calling it twice with the same arguments
   gives the same result, and at strength 100 quantizing the result again changes nothing.

### Your own test must have these four slots (exact names)
`strength_zero_changes_nothing`, `halfway_ticks_move_to_the_larger_line`,
`invalid_grid_and_strength_are_rejected`, `length_is_never_quantized_to_zero`. Test more than those four - the
acceptance criteria below are what you have to show.

## Acceptance criteria
- [ ] Strength 100 with a grid of 24 puts the starts `1, 11, 12, 13, 25, 1000` at `0, 0, 24, 24, 24, 1008`; strength
      0 changes nothing (apart from the clamps in rules 3 and 4); a halfway tick (24 with a grid of 48) goes to the
      larger line (48).
- [ ] Intermediate strengths scale the distance, rounding the scaled move half up: `50`/grid 48/strength 50 -> `49`,
      `51`/48/25 -> `50` (a move of -3, -0.75 rounds to -1), `47`/48/50 -> `48`, `100`/48/99 -> `96`, `100`/48/1 ->
      `100`, and `37`/grid 16/strength 50 -> `35` (a move of -5, -2.5 rounds up to -2, not to -3).
- [ ] Positions never go below 0 (a note starting at -50 with a grid of 48 ends at 0), lengths are untouched when
      `quantizeLength` is false, and a length is never quantized to 0.
- [ ] Order and count are kept for an unsorted input with repeated positions; `key` and `volume` are unchanged; the
      input vector is unchanged after a call, valid or invalid.
- [ ] Invalid grid (0, -1) and invalid strength (-1, 101) return `std::nullopt` with exactly the two messages above,
      in that precedence order; grid 1 and strengths 0 and 100 are accepted; empty input gives an empty result; a
      null `error` pointer does not crash.
- [ ] `QuantizeNotesTest` has the four named slots, needs no engine, and passes; the build is warning-free and every
      unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Notes or grids whose nearest grid line does not fit in an `int`: undefined here, not checked.
- Everything except the 5 files above. No CLI, no GUI, no `PianoRoll`, no `MidiClip`/`Note`/`TimePos` change, no
  plugin, no `main.cpp`, no existing class.
- No swing/groove template, no humanize, no tempo or time-signature handling, no converting this to or from
  `Note`/`MidiClip` - a later package does that.
- No tick values near `INT_MAX`: `position`, `length` and `gridTicks` are ordinary song positions in `int`.

## Git
- Branch `wp-1019-quantize-notes-to-a-grid` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1019: quantizeNotes - move notes toward a tick grid by a strength percentage`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1019-quantizenotes-move-notes-toward.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1019-quantize-notes-to-a-grid` from the integration HEAD (`0ff084386`). Not pushed, not merged.
In the pasted output below, `<workspace>` / `<worktree>` stand in for the absolute path prefix (repo rule: no
`/home/...` paths in docs); everything else is the verbatim tool output.

### Files (exactly the 5 + this task file)
`include/QuantizeNotes.h`, `src/core/QuantizeNotes.cpp` (new), `src/core/CMakeLists.txt` (one added line
`core/QuantizeNotes.cpp`, between `core/ProjectVersion.cpp` and `core/RemotePlugin.cpp` - case-insensitive sorted
position of the list as it stands), `tests/src/core/QuantizeNotesTest.cpp` (new), `tests/CMakeLists.txt` (one added
line `src/core/QuantizeNotesTest.cpp`, between `src/core/ProjectVersionTest.cpp` and
`src/core/RelativePathsTest.cpp`). Nothing else is touched - `git status --short` before committing:

```
$ git status --short
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1019-quantizenotes-move-notes-toward.md
?? include/QuantizeNotes.h
?? src/core/QuantizeNotes.cpp
?? tests/src/core/QuantizeNotesTest.cpp
```

`git diff` of the two CMake files is exactly those two added lines (2 files changed, 2 insertions(+), no other hunk,
list order kept) - pasted in the commit.

### Build + unit tests (real commands, real output)

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "BUILD_DIR=$B"
BUILD_DIR=<worktree>/build/lzb.mi7meB
```
exited 0. The build compiled the new TU and built and ran the new test:

```
$ grep -n "QuantizeNotes" "$B/lz_build.log"
219:[ 17%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/QuantizeNotes.cpp.o
260:[ 41%] Automatic MOC for target QuantizeNotesTest
293:[ 46%] Building CXX object tests/CMakeFiles/QuantizeNotesTest.dir/src/core/QuantizeNotesTest.cpp.o
295:[ 46%] Linking CXX executable QuantizeNotesTest
309:[ 49%] Built target QuantizeNotesTest
410:12/24 Test #14: QuantizeNotesTest ................   Passed    0.08 sec
```

Warning-free. To prove it for the new translation units rather than relying on ccache, all three new files were
touched and the same build dir rebuilt with `--test`:

```
$ touch include/QuantizeNotes.h src/core/QuantizeNotes.cpp tests/src/core/QuantizeNotesTest.cpp
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"
<worktree>/build/lzb.mi7meB
exit=0
$ grep -c "warning:" "$B/lz_build.log"
0
$ grep -in "warning" "$B/lz_build.log"
(no match)
$ grep -c "error:" "$B/lz_build.log"
0
```
The first (full-configure) build log additionally contains two lines
`Warning: dropping duplicate messages in '<worktree>/data/locale/bs.qm'` and `.../sr.qm'` - lrelease output about
pre-existing upstream translation files, unrelated to this package (no `data/` file is touched); they contain no
compiler `warning:` and the incremental log above has no match for "warning" at all.

Full unit-test suite, whole tree, run by the build tool (`ctest --output-on-failure -j 8`) and re-run by hand:

```
24/24 Test  #3: AiSidecarClientTest ..............   Passed   15.88 sec
100% tests passed, 0 tests failed out of 24

Total Test time (real) =  15.89 sec
```

The new test's own slots, from the built binary (`$B/tests/QuantizeNotesTest`, `QT_QPA_PLATFORM=offscreen`) - the
four slot names the task requires are there, and no slot needs an engine (no `Engine::init` anywhere in the file;
the whole test runs in 53 ms):

```
PASS   : QuantizeNotesTest::initTestCase()
PASS   : QuantizeNotesTest::strength_zero_changes_nothing()
PASS   : QuantizeNotesTest::halfway_ticks_move_to_the_larger_line()
PASS   : QuantizeNotesTest::strength_100_puts_every_start_exactly_on_the_grid()
PASS   : QuantizeNotesTest::intermediate_strengths_round_the_scaled_move_half_up()
PASS   : QuantizeNotesTest::negative_positions_never_land_below_zero()
PASS   : QuantizeNotesTest::order_count_key_and_volume_are_kept()
PASS   : QuantizeNotesTest::length_is_never_quantized_to_zero()
PASS   : QuantizeNotesTest::the_length_is_quantized_on_its_own()
PASS   : QuantizeNotesTest::grid_of_1_and_grids_larger_than_a_bar_are_accepted()
PASS   : QuantizeNotesTest::invalid_grid_and_strength_are_rejected()
PASS   : QuantizeNotesTest::empty_input_gives_an_empty_result()
PASS   : QuantizeNotesTest::no_note_ever_overshoots_its_grid_line()
PASS   : QuantizeNotesTest::cleanupTestCase()
Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 53ms
```

### Acceptance criteria -> the slot that shows it

| criterion | slot(s) | what is asserted |
| --- | --- | --- |
| grid 24 / strength 100 puts `1, 11, 12, 13, 25, 1000` at `0, 0, 24, 24, 24, 1008`; strength 0 changes nothing; a halfway tick (24, grid 48) goes to the larger line | `strength_100_puts_every_start_exactly_on_the_grid`, `strength_zero_changes_nothing`, `halfway_ticks_move_to_the_larger_line` | the six starts compared as a list; at strength 0 all six notes come back byte-identical (`describe(*result) == describe(notes)`, lengths `30/30/30/30/0/7` included); 24->48, 72->96, -24->0, 12->24, 36->48 with a grid of 24, 8->16 with a grid of 16 |
| intermediate strengths scale the distance, rounding the scaled move half up | `intermediate_strengths_round_the_scaled_move_half_up` | a 9-row table, each row `(position, grid, strength, expected, line)`: 50/48/50->49, 50/48/33->49, 51/48/25->50, 47/48/50->48, 100/48/99->96, 100/48/1->100, 37/16/50->35, 23/48/50->12, 0/48/50->0; every row also compared at strength 100 against its stated line, and checked to move toward that line and never past it |
| positions never below 0; lengths untouched when `quantizeLength` is false; a length is never quantized to 0 | `negative_positions_never_land_below_zero`, `length_is_never_quantized_to_zero`, `the_length_is_quantized_on_its_own`, `strength_zero_changes_nothing` | `-50`/grid 48 gives 0 at strengths 0, 1, 50 and 100; five negative starts x 7 strengths x 6 grids all >= 0; length 0 stays 0 at strengths 0/33/100 with `quantizeLength` false; length 3->1 at strength 100, length 0->1 at strength 0, length 1->1, length 20->10 at strength 50 and ->1 at strength 100; lengths >= 1 over 3 strengths x 4 lengths |
| order and count kept for unsorted input with repeated positions; `key`/`volume` unchanged; the input vector unchanged after a valid and an invalid call | `order_count_key_and_volume_are_kept` | 6 notes, unsorted, three of them identical at position 7 (keys 60, 60, 61): result is 6 notes in the same order `96,10,5,50 / 0,3,60,100 / 0,3,60,100 / 0,3,61,1 / 24,9,62,0 / 0,0,0,0` (key and volume carried through per note, including volume 0 and key 0), and `describe(notes)` is still the original after the valid call and after a rejected one |
| invalid grid (0, -1) and invalid strength (-1, 101) -> `std::nullopt` with exactly the two messages, in that precedence order; grid 1 and strengths 0 and 100 accepted; empty input -> empty result; null `error` does not crash | `invalid_grid_and_strength_are_rejected`, `empty_input_gives_an_empty_result`, `grid_of_1_and_grids_larger_than_a_bar_are_accepted` | grids 0, -1, -192 -> `"grid must be at least 1 tick"` exactly; strengths -1, 101, -1000 -> `"strength must be between 0 and 100"` exactly; grid 0 + strength 200 and grid -48 + strength -1 both report the grid message; grid 0 with `error = nullptr`, and strength 101 with an explicit `nullptr`, return `nullopt` without crashing; grid 1 at strengths 0 and 100 accepted, grid 384 (two bars) accepted; on success an `error` pre-set to `"unchanged"` is still `"unchanged"`; an empty vector gives 0 notes and the two argument checks still fire on it |
| the four named slots, no engine, passes, warning-free build, every unit test passes | the outputs above | 14/14 slots pass, 24/24 ctest, 0 `warning:` / 0 `error:` in the rebuild log |

Two more slots go past the criteria: `the_length_is_quantized_on_its_own` pins the spec's `(23, 50)` examples -
`(0, 48)` at strength 100 and `(12, 49)` at strength 50 - shows the length is quantized on its own and not derived
from the end tick, and pins `length 150000000`, grid `100000000`, strength 50 -> `175000000` (the 64-bit product:
that move x strength is 2.5e9, which does not fit in an `int`). `no_note_ever_overshoots_its_grid_line` sweeps 7
grids x 901 positions (-300..600) x 8 strengths and, for every point, re-derives rule 1 **independently in the test**
(`low = floor(position / grid) * grid` with division that rounds toward -infinity, nearest line by `2 * offset`,
floored to 0) and requires strength 100 to equal it, and every intermediate strength to move toward that line and no
further - that sweep is what pins the "exactly `TimePos::quantize`'s rule" claim without calling `TimePos`.

### The tests bit me first (three wrong expectations, no implementation bug)
`QCOMPARE(describe(x), QStringList{"a", "b"})` does not compile: the macro reads the list's commas as its own
argument separators ("QCOMPARE passed 3 arguments, but takes just 2"), so the test builds its expected lists with the
`strings()` / `qs()` call helpers instead. Then three of my own expectations were wrong and the implementation was
right: a length of 20 with a grid of 48 at strength 50 is a move of -20, half of which is -10 -> 10, not 1 (I had
multiplied wrong); and a "never past the line" check written as `(moved >= 0) == (distance >= 0)` wrongly rejected a
strength-1 note that does not move at all - it now allows a zero move. All three are in the committed test.

### Invariants of the implementation (read the code, checked by grep)
- `src/core/QuantizeNotes.cpp` includes exactly one header (`"QuantizeNotes.h"`). No engine, GUI, `Song`, `Note`,
  `MidiClip` or `TimePos` reference: `grep -nE "Engine|Song|TimePos|MidiClip|PianoRoll" include/QuantizeNotes.h
  src/core/QuantizeNotes.cpp` -> no match, and the only `NoteInTicks` in the header is its own struct.
- Nothing printed or logged: `grep -nE "qDebug|qInfo|qWarning|qCritical|qFatal|qCDebug|std::cout|std::cerr|std::clog|
  printf|puts|stdout|stderr" include/QuantizeNotes.h src/core/QuantizeNotes.cpp` -> one hit, the word "puts" in the
  header's doc comment ("100 puts it exactly on the nearest grid line").
- Rule 1: `floorToGrid()` uses `floorDiv()`, which corrects C++'s toward-zero division (`-50 / 48` is `-1` in C++, so
  the plain `/` would have given `low = -48` instead of `-96`); the halfway test is `2 * offset >= gridTicks` ->
  the larger line, computed as `qint64(2) * offset` so the doubling cannot overflow.
- Rule 2: `scaledMove()` is `floorDiv(move * strength + 50, 100)` - the spec's `round_half_up`, toward positive
  infinity for a negative move as well (a `-2.5` becomes `-2`, never `-3`), with the product in `qint64`.
- Rules 3 and 4 are one `minValue` clamp in `quantizeTick()`: 0 for the position, 1 for the length; the length is only
  touched when `quantizeLength` is true, and then on its own (`note.length`, never `position + length`).
- The checks run before the loop, grid first, and return `std::nullopt` without touching anything; `*error` is only
  written on failure and only when the pointer is non-null; the input vector is read through a const reference and
  each result note starts as a copy of the input note, so `key` and `volume` are carried through untouched.
- Defaults are in the declaration only (header), as the interface states, and the test calls through them:
  `lmms::quantizeNotes(notes, 24, 0)` and `lmms::quantizeNotes(none, 48, 50)` give no `quantizeLength` and no `error`
  at all, `lmms::quantizeNotes({note(0, 3)}, 48, 100, true)` gives no `error`, and a null `error` is passed explicitly
  in `invalid_grid_and_strength_are_rejected`.

### Notes for the reviewer
- Nothing calls `quantizeNotes()` yet, as specified: no CLI action, no GUI, no caller. `NoteInTicks` is not converted
  to or from `Note`/`MidiClip` anywhere.
- `PianoRoll::quantizeNotes()`, `TimePos::quantize()` and `Note::quantized()` are untouched and not called - the
  integer rule is implemented here, as the task requires.
- Out-of-scope inputs are not checked, as specified: a nearest line that does not fit in an `int` is undefined here.
- No `PROPOSE:` notes - nothing outside the 5 files needed to change.
