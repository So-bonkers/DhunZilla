---
id: WP-1023
title: diffProjectSummaries() - what changed between two projectSummary() objects, as one deterministic list
phase: D
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/ProjectDiff.h, src/core/ProjectDiff.cpp, src/core/CMakeLists.txt, tests/src/core/ProjectDiffTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §4: every named op of the command layer has to be **previewable as a diff** before it is applied
("raise the high-pass to 80 Hz on Vocals - apply?"), and §4b's copilot shows the same preview before it acts. The
session is already readable as one JSON object - `projectSummary()` (WP-1013, on `main`) - so what is missing is the
comparison: given the summary before an op and the summary after it, list exactly what changed, in an order that is
the same every run so a preview and a test can both depend on it. This package is only that comparison: a pure
function from two `QJsonObject`s to a list of changes. It never sees a song, a track, a clip or the mixer, so it works
from the GUI, from a CLI and from a test alike. No CLI, no GUI, no op, no undo here.

Existing code this package reuses (read it first, do not reimplement or change it): `projectSummary()`
(`include/ProjectSummary.h`, `src/core/ProjectSummary.cpp`) - what produces the objects this function compares, and
what its keys mean; `include/StemBundle.h` and `src/core/AudioAnalysis.cpp` - the file style (GPL header,
`namespace lmms`, tabs); `include/QuantizeNotes.h` (WP-1019) - the shape of a pure core function with a plain struct
result. Qt's `QJsonObject`/`QJsonArray`/`QJsonValue` are already used in LMMS core - no new dependency.

Verified facts about this Qt (5.15.13), all measured on this base - do not re-derive them, and do not write the
comparisons differently "to be safe":
- `QJsonValue` has ONE number type: every number, written `120` or `120.0`, is a `double`. So
  `QJsonValue(1) == QJsonValue(1.0)` is true, `QJsonValue(1) == QJsonValue(1.0000000001)` is false,
  `QJsonValue(1) == QJsonValue(true)` is false and `QJsonValue(1) == QJsonValue("1")` is false.
- A `QJsonValue` that holds no value at all is `QJsonValue(QJsonValue::Undefined)`. `QJsonValue()` is **not** that:
  this Qt declares the constructor as `QJsonValue(Type = Null)`, so a default-constructed one is a JSON null -
  `QJsonValue().isNull()` is true, `QJsonValue().isUndefined()` is false. Undefined and null are different values:
  `QJsonValue(QJsonValue::Undefined) == QJsonValue(QJsonValue::Null)` is false. `someObject.value("missingKey")`
  answers an undefined value, and `someObject["missingKey"]` on an object you are allowed to modify answers a null
  AND INSERTS it under that key (measured: `contains()` is true afterwards). So decide an added or removed key from the
  two key sets (`keys()`/`contains()`), never from a lookup of a possibly missing key - a lookup makes such a key come
  out as a `changed` change instead - and a test that looks at the empty side of an added or removed change has to
  read `type()`, because comparing with `==` cannot tell these three apart the way you expect.
- `QJsonObject` walks and prints its keys in `QString` order, which puts upper case and `_` before lower case: the
  keys `zebra, alpha, tracks, Tempo, mixerChannels, _x` come back as `Tempo, _x, alpha, mixerChannels, tracks, zebra`.
  Never rely on that: the list you return is sorted by rule 10 below, whatever order the walk happened to be in.
- `QString::operator<` compares code units, not numbers: `"tracks[10]/name" < "tracks[2]/name"` is true, `"tracks[10]"
  < "tracks[1]"` is true (a `0` comes before a `]`), and so is `"trackZoo/x" < "tracks"`.
- `projectSummary()` gives exactly these keys today - top level `length`, `mixerChannels`, `tempo`, `timeSignature`
  (`numerator`, `denominator`), `tracks`; per track `clipCount`, `clips`, `mixerChannel`, `muted`, `name`, `solo`,
  `type`; per clip `length`, `position` and, for sample clips only, `sampleFile`; per mixer channel `index`, `name`,
  `volume`, `muted`, `solo`, `sends`; per send `amount`, `to`. Its numbers are already rounded to 2 decimals, so two
  summaries of one unchanged song are equal and diff to an empty list. Your function must not assume that key set:
  keys it does not know are compared like every other key (rule 4).

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/ProjectDiff.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_PROJECT_DIFF_H`, GPL header like `include/QuantizeNotes.h`. `<vector>`, `<QJsonObject>`, `<QJsonValue>` and
  `"lmms_export.h"` are what it needs to declare this.
- `src/core/ProjectDiff.cpp` (new) - the implementation. No engine header, no song model, no GUI header, nothing
  printed.
- `src/core/CMakeLists.txt` - ONE added line `	core/ProjectDiff.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is). Add nothing else, change nothing else.
- `tests/src/core/ProjectDiffTest.cpp` (new) - QtTest class `ProjectDiffTest`, `QTEST_GUILESS_MAIN(ProjectDiffTest)`.
  The function needs no engine, so no `Engine::init` anywhere in this test; fixtures are `QJsonObject`s built in the
  test (from JSON text or by hand), never files on disk - no `QFile`, no `QTemporaryDir`, no `QSaveFile` in it.
- `tests/CMakeLists.txt` - ONE added line `	src/core/ProjectDiffTest.cpp`, in that list's existing sorted position.
(+ `TASKS/WP-1023-diffprojectsummaries-what-changed-betwee.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct ProjectChange
{
	QString path;
	QString kind;
	QJsonValue oldValue;
	QJsonValue newValue;

	bool operator==(const ProjectChange& other) const = default;
};

LMMS_EXPORT std::vector<ProjectChange> diffProjectSummaries(
	const QJsonObject& before,
	const QJsonObject& after);

} // namespace lmms
```
There are no defaults, no out-parameters and no error case: every pair of objects has an answer.

### The rules
1. **Objects are compared key by key.** Both sides' keys are looked at. A key both sides have is compared
   recursively (rules 2, 5, 6, 7). A key only in `before` gives exactly ONE `removed` change carrying its whole value
   in `oldValue`; a key only in `after` gives exactly ONE `added` change carrying its whole value in `newValue`.
   Nothing inside an added or removed value is reported separately, however large or deep it is.
2. **The side that has no value is an undefined `QJsonValue`.** `oldValue` of an `added` change and `newValue` of a
   `removed` change are written `QJsonValue(QJsonValue::Undefined)`: `type()` is `QJsonValue::Undefined` and
   `isUndefined()` is true. A default-constructed `QJsonValue()` is a JSON null in this Qt (the fact above), so it is
   the wrong marker here, and so is `QJsonValue(QJsonValue::Null)`. This is the same for every `added` or `removed`
   change - a key only one side has (rule 1), a leftover of a name-matched array (rule 5) and an entry past the end of
   a positional array (rule 6) - and the side that does have a value carries that entry's whole value. A `changed`
   change always carries both values.
3. **`kind` is exactly one of three words**, as a `QString`: `added`, `removed` or `changed`. Nothing else, no
   capitalisation, no prefix.
4. **Keys the summary does not know are compared exactly like the keys it does**, at the top level and at any depth,
   under a known key or an unknown one: `{"dz": {"notes": {"key": "C"}}}` against `{"dz": {"notes": {"key": "A"}}}`
   gives one `changed` change whose path is `dz/notes/key`. A key holding a JSON `null` is a value: `{"a": null}`
   against `{}` is one `removed` change for `a` (see the Qt fact above - use `contains()`/`keys()`, never a lookup of
   a possibly missing key).
5. **The arrays under the top-level `tracks` and `mixerChannels` keys are matched by name**, not by position. The
   match key of an entry is its `name`, when the entry is an object whose `name` is a string; entries are paired by
   order of appearance - the first entry of a name in `before` with the first entry of that name in `after`, the
   second with the second, and so on. A pair is compared entry by entry (rules 1, 4, 6, 7) whatever position it has
   in either array, so reordering `tracks` or the mixer channels alone gives an empty list. An entry that has no
   string `name` - no `name` key, `name` null or a number, or an entry that is not an object at all - is never paired
   with anything: it is reported whole, `removed` from `before` or `added` in `after`. So renaming a track is one
   `removed` change and one `added` change, never a `changed` change of its `name`.
6. **Every other array is matched by position**: `clips`, `sends`, and any array at any depth under any other key -
   including a key called `tracks` or `mixerChannels` that is not at the top level. Index 0 is compared with index 0
   and so on; the entries past the end of the shorter array are reported whole, `removed` or `added`. This holds
   whatever an entry is - an object, an array or a plain value - and at any depth: `{"g": [[1, 2]]}` against
   `{"g": [[1, 3, 4]]}` gives `changed g[0][1]` and `added g[0][2]`, and `{"g": [1, 2, 3]}` against `{"g": [1, 5]}`
   gives `changed g[1]` and `removed g[2]`.
7. **Paths** (a `QString`, built exactly like this): the top level is empty, so a top-level key is just its name
   (`tempo`); a key inside an object is the object's path plus `/` plus the key (`timeSignature/numerator`); an entry
   of an array at path P is `P[index]` (`tracks[2]`, `tracks[2]/clips[0]/position`, `mixerChannels[1]/sends[0]/amount`).
   Which array an index is taken from: **only the index of an array entry that is itself reported whole as `removed`
   is its position in `before`.** Every other index in a path - the index of a `changed` or of an `added` entry, and
   every parent index belonging to a pair found by name under rule 5 - is that entry's position in `after`, **also in
   the path of a `removed` change**. A pair's path therefore always says where that entry is **in the new summary**,
   even when it sits somewhere else in the old one and even when what is reported is something being taken out of it.
   Example: `tracks` before `[A{x: 1, clips: [c0, c1]}, B]` against after `[B, A{clips: [c0]}]` gives
   `removed tracks[1]/x` and `removed tracks[1]/clips[1]` - the pair named `A` sits at index 1 of the new summary, so
   everything inside it is addressed there, while the `1` of `clips[1]` is the position of the removed clip itself in
   `before`. A mixer channel that moved the same way: `mixerChannels` before `[M{sends: [s0, s1]}, N]` against after
   `[N, M{sends: [s0]}]` gives `removed mixerChannels[1]/sends[1]`.
8. **A value that is not an object on both sides and not an array on both sides is compared as one value**: equal →
   no change, different → exactly ONE `changed` change carrying both values. Equality is `QJsonValue`'s own: numbers
   by their `double` value with NO tolerance (no rounding, no epsilon, no `qFuzzyCompare`), strings exactly and
   case-sensitively, bools exactly, a JSON null equal only to a JSON null, and values of different types - `false`
   where `0` is, `"120"` where `120` is - never equal.
9. **A type change is one `changed` change**: an object where an array is, an object where a number is, a number
   where a null is - one change carrying both whole values, with no walk into either of them.
10. **The result is ordered, so the same pair of objects always gives the same list in the same order**: sorted by
    `path` with `QString::operator<`, and entries with the same path sorted by `kind` with `QString::operator<`
    (which puts `added` before `changed` before `removed`). Same-path entries happen when one entry is removed and
    another added at the same array position - e.g. `added tracks[1]` before `removed tracks[1]`. Sorting is by
    plain string, so `tracks[10]` comes before `tracks[1]` and therefore before `tracks[2]`. `QString::operator<`
    compares UTF-16 code units: case-sensitive and never locale-aware - not `Qt::CaseInsensitive`, not
    `QString::localeAwareCompare`, not a sort by the numbers inside `tracks[...]`. So the keys `b, B, _x, a, Tempo`
    order as `B, Tempo, _x, a, b`, exactly like the `QJsonObject` walk in the facts above: `{"b": 1, "B": 1, "_x": 1,
    "a": 1, "Tempo": 1}` against `{}` is `added B`, `added Tempo`, `added _x`, `added a`, `added b`.
11. **Nothing else happens, and nothing is touched.** Both arguments are only read and must be exactly as they were
    after the call; two calls with the same two objects give the same list. No engine and no song model: no `#include`
    of a header whose name contains `Engine`, `Song`, `Track`, `TrackContainer`, `Mixer` or `Clip` and ends in `.h`, no
    `Engine::`, `Song::` or `Mixer::`, no `projectSummary(` call; no GUI header (`QApplication`, `QWidget`,
    `QPushButton`, `QMainWindow`, anything under `widgets/`); no file access (`QFile`, `QDir`, `QTemporaryDir`,
    `QSaveFile`, `fopen`, `ifstream`, `ofstream` - code only); no global or static state; nothing
    printed (`qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`,
    `cout`, `cerr`, `clog`, `printf`, `fprintf`, `puts`, `fputs`, `stdout`, `stderr` - code only: naming one of them in
    a comment is fine). No new dependency.

### Your own test must have these four slots (exact names)
`identical_summaries_give_an_empty_list`, `tracks_are_matched_by_name_not_by_index`,
`the_paths_and_the_order_are_exact`, `numbers_compare_without_any_tolerance`.
Test more than those four - the acceptance criteria below are what you have to show.

## Acceptance criteria
- [ ] Identical objects - including the same object handed in twice and two empty objects - give an empty list, and
      the same call twice gives the same list.
- [ ] A key only on one side is one change carrying the whole value with the other side undefined (checked with
      `type()`): a whole nested object counts as one change, and `{"a": null}` against `{}` is a `removed` change.
      Unknown keys and unknown nested keys are compared like known ones.
- [ ] Tracks: reordering alone gives nothing; a change inside a track that also moved is reported at its position in
      the NEW summary; repeated names pair up by order of appearance; renaming a track is one `removed` and one
      `added`; an entry whose `name` is missing or not a string is never paired. Mixer channels behave the same -
      putting a channel in the middle reports one `added` channel plus the changed `index` of every channel after it.
      And per rule 7's example: a key removed inside a track that moved, and a send removed inside a channel that
      moved, are addressed at the pair's NEW index as well (`removed tracks[1]/x`, `removed tracks[1]/clips[1]`,
      `removed mixerChannels[1]/sends[1]`).
- [ ] Clips, sends and any array under an unknown key are matched by position - including an unknown key that
      happens to be called `tracks`, an array nested inside an array (`g[0][1]`) and an array of plain values. Every
      added or removed entry asserts its whole value on the one side and `isUndefined()` on the other.
- [ ] `1` against `1.0` gives nothing; `1` against `1.0000000001`, `0.5` against `0.7`, `false` against `0` and
      `120` against `"120"` each give one `changed`.
- [ ] One object against one array (or one number) is ONE `changed` carrying both values.
- [ ] A diff with many changes is asserted as an exact list of `kind` + `path` pairs, in the order of rule 10,
      including `tracks[10]` before `tracks[1]`, `added` before `removed` for one and the same path, and the keys
      `b, B, _x, a, Tempo` in code-unit order (`B`, `Tempo`, `_x`, `a`, `b`).
- [ ] `ProjectDiffTest` has the four named slots, needs no engine, and passes; the build is warning-free and every
      unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Values that are not JSON: a `QJsonValue` holding NaN or infinity inside an object is undefined behaviour here, and
  is not checked.
- Object keys that are the empty string, and keys containing `/`, `[` or `]`. Rule 7 builds a path as "the object's
  path + `/` + the key", so such a key can make two different places answer one and the same path and kind (an empty
  key also makes that rule's top-level shortcut differ from its general case). Nothing here disambiguates that, and
  it is not checked; no key `projectSummary()` produces contains one of them.
- Everything except the 5 files above. No CLI action, no GUI, no `main.cpp`, no change to `projectSummary`,
  `Song`/`Track`/`Mixer`/`Clip` or any other class, no plugin, no new dependency, no network.
- No producing the summaries (that is `projectSummary()`), no applying a change list to a song, no undo checkpoint,
  no command-layer op, no serialising the change list to JSON or text, no human-readable rendering of a change.
- No smarter matching: only `tracks` and `mixerChannels` are matched by name; clips and sends are positional, and a
  renamed track is a removal plus an addition by design.

## Git
- Branch `wp-1023-diff-project-summaries` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1023: diffProjectSummaries - the changes between two session summaries as one list`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1023-diffprojectsummaries-what-changed-betwee.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

## Previous attempt failed
| WP-1023-diffprojectsummaries-what-changed-betwee | 0 | 27 | wp-1023-diff-project-summaries@9e5fa5074 | FAIL (logs/WP-1023-diffprojectsummaries-what-changed-betwee.check.log) | 3.21M (out 56K, uncached in 60K, 48 req) | triage |

The last hidden check reported these failing assertions (fix them this time):

- FAIL cmake_core_list

## This attempt

Branch `wp-1023-diff-project-summaries` from the integration base HEAD `9341c5e99` (WP-1034).
Files staged, exactly the 5 of the spec plus this task file:

```
include/ProjectDiff.h            (new)
src/core/ProjectDiff.cpp         (new)
src/core/CMakeLists.txt          (one added line)
tests/src/core/ProjectDiffTest.cpp (new)
tests/CMakeLists.txt             (one added line)
TASKS/WP-1023-diffprojectsummaries-what-changed-betwee.md
```

### What the failing `cmake_core_list` was, and how it is fixed here

The previous attempt added its line between `core/ProjectRenderer.cpp` and
`core/ProjectSummary.cpp` - wrong, `ProjectDiff` sorts before `ProjectJournal`
(`projectd...` < `projectj...`). Here it is added once, in the list's own
case-insensitive sorted position, and nothing else in either file changed:

```
$ git diff -- src/core/CMakeLists.txt tests/CMakeLists.txt
diff --git a/src/core/CMakeLists.txt b/src/core/CMakeLists.txt
index e72d337c0..57125aded 100644
--- a/src/core/CMakeLists.txt
+++ b/src/core/CMakeLists.txt
@@ -72,6 +72,7 @@ set(LMMS_SRCS
 	core/PluginIssue.cpp
 	core/PluginFactory.cpp
 	core/PresetPreviewPlayHandle.cpp
+	core/ProjectDiff.cpp
 	core/ProjectJournal.cpp
 	core/ProjectRenderer.cpp
 	core/ProjectSummary.cpp
diff --git a/tests/CMakeLists.txt b/tests/CMakeLists.txt
index 49b4bda94..2c5ec2cbf 100644
--- a/tests/CMakeLists.txt
+++ b/tests/CMakeLists.txt
@@ -22,6 +22,7 @@ set(LMMS_TESTS
 	src/core/Loudness1770Test.cpp
 	src/core/MathTest.cpp
 	src/core/MidiFileReaderTest.cpp
+	src/core/ProjectDiffTest.cpp
 	src/core/ProjectSummaryTest.cpp
 	src/core/ProjectVersionTest.cpp
 	src/core/QuantizeNotesTest.cpp
```

(`git diff --stat` for the two files: `2 files changed, 2 insertions(+)` - one line each,
nothing removed or reordered.)

### Build, warning-free, and every unit test

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1023-diffprojectsummaries-what-changed-betwee/build/lzb.QdadCG
$ grep -icE "warning:" "$B/lz_build.log"
0
$ tail -4 "$B/lz_build.log"
100% tests passed, 0 tests failed out of 33

Total Test time (real) =  16.33 sec
```

Both new sources are in the library and the new test ran in that same run:

```
$ grep -nE "ProjectDiff" "$B/lz_build.log"
545:[ 29%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ProjectDiff.cpp.o
921:[ 55%] Building CXX object tests/CMakeFiles/ProjectDiffTest.dir/src/core/ProjectDiffTest.cpp.o
939:[ 58%] Linking CXX executable ProjectDiffTest
1618:      Start 19: ProjectDiffTest
1619:12/33 Test #19: ProjectDiffTest ..................   Passed    0.01 sec
```

### The new test: the four named slots and six more, no engine

```
$ QT_QPA_PLATFORM=offscreen "$B/tests/ProjectDiffTest"
********* Start testing of ProjectDiffTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : ProjectDiffTest::initTestCase()
PASS   : ProjectDiffTest::identical_summaries_give_an_empty_list()
PASS   : ProjectDiffTest::tracks_are_matched_by_name_not_by_index()
PASS   : ProjectDiffTest::a_change_inside_a_moved_pair_is_addressed_where_it_is_now()
PASS   : ProjectDiffTest::other_arrays_are_matched_by_position()
PASS   : ProjectDiffTest::numbers_compare_without_any_tolerance()
PASS   : ProjectDiffTest::a_type_change_is_one_changed_change_carrying_both_whole_values()
PASS   : ProjectDiffTest::keys_only_one_side_has_carry_their_whole_value()
PASS   : ProjectDiffTest::the_paths_and_the_order_are_exact()
PASS   : ProjectDiffTest::both_arguments_are_only_read()
PASS   : ProjectDiffTest::cleanupTestCase()
Totals: 11 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
```

Fixtures are JSON text parsed in the test; the file contains no `QFile`,
`QTemporaryDir`, `QSaveFile` and no `Engine::` anywhere (`grep -c` for them: 0).

### Acceptance criteria, and where each is shown

- Identical objects - same object twice, two separately built identical objects, two
  empty objects - give an empty list, and one pair called twice gives the same list
  (`QCOMPARE(first, second)` through `ProjectChange::operator==`, values included):
  `identical_summaries_give_an_empty_list`.
- Key only on one side: one change, whole value on the one side, the other side
  asserted with `type() == QJsonValue::Undefined` and `!isNull()`; a whole nested
  object is one change; `{"a": null}` against `{}` is `removed a null -> undefined`;
  `{"dz": {"notes": {"key": "C"}}}` against `...{"key": "A"}}}` is
  `changed dz/notes/key`: `keys_only_one_side_has_carry_their_whole_value`.
- Tracks: reorder alone -> empty; a change inside a moved track ->
  `changed tracks[1]/muted`; repeated names pair by order of appearance
  (`changed tracks[1]/v number:3 -> number:9`, `changed tracks[2]/v number:2 -> number:8`);
  a rename -> `added tracks[0]` + `removed tracks[0]`, both whole entries; an entry
  with no string `name` (missing, null, a number, or not an object at all) is never
  paired: `tracks_are_matched_by_name_not_by_index`. Mixer channels the same way, and
  a channel put in the middle gives `added mixerChannels[1]` plus
  `changed mixerChannels[2]/index`, `changed mixerChannels[3]/index`:
  `a_change_inside_a_moved_pair_is_addressed_where_it_is_now`.
- Rule 7's examples, verbatim: `removed tracks[1]/clips[1]` and `removed tracks[1]/x`
  for the track that moved to index 1, and `removed mixerChannels[1]/sends[1]` for the
  channel that moved to index 1: same slot as above.
- Clips, sends and every other array by position - an unknown key called `tracks` not
  at the top level (`changed dz/tracks[0]/name`, `changed dz/tracks[1]/name`), an array
  inside an array (`changed g[0][1]`, `added g[0][2]`), an array of plain values
  (`changed g[1]`, `removed g[2]`), and every added/removed entry asserts its whole
  value on one side and `isUndefined()` on the other:
  `other_arrays_are_matched_by_position`.
- Numbers: `1` vs `1.0` and `120` vs `120.0` -> nothing; `1` vs `1.0000000001`, `0.5`
  vs `0.7`, `false` vs `0`, `120` vs `"120"` -> one `changed` each, both values shown:
  `numbers_compare_without_any_tolerance`.
- Type change is ONE `changed` carrying both whole values (object -> array,
  number -> object, array -> object, null -> number), no walk into either:
  `a_type_change_is_one_changed_change_carrying_both_whole_values`.
- Many changes asserted as an exact `kind path` list in rule 10's order, both
  directions of the same pair, including `tracks[10]/muted` before `tracks[1]/muted`
  before `tracks[2]/solo`, `added tracks[12]` before `removed tracks[12]`, and
  `added B`, `added Tempo`, `added _x`, `added a`, `added b` (with the reverse
  direction giving `removed B` ... `removed b`): `the_paths_and_the_order_are_exact`.
- Rule 11: both arguments compared against copies before and after each call, and the
  two calls compared: `both_arguments_are_only_read`. The implementation includes only
  `ProjectDiff.h`, `<algorithm>`, `<QJsonArray>`, `<QHash>`, `<QStringList>`,
  `<QVector>`; a grep of the two files for `Engine`, `Song`, `Mixer`, `Track`, `Clip`,
  `QFile`, `QDir`, `QSaveFile`, `fopen`, the logging macros and the streams finds them
  only in prose comments - never in an `#include` and never in code. There is no
  `static` or global state, and no key is looked up in an object that may not have it
  (`keys()`/`contains()`/`value()` only, never `operator[]`, which would insert a null).

### Things found on the way

- The build type this kit uses (`RelWithDebInfo`) defines `NDEBUG`, so `Q_ASSERT` is
  compiled out: a mistyped JSON fixture would quietly become an empty object and a test
  would then check the wrong thing. It did exactly that during this attempt. The fixture
  helper now reports a bad fixture through `QTest::qFail()` (not `Q_ASSERT`, and not
  `QFAIL`, whose `return;` does not compile in a function that answers an object), so a
  broken fixture fails the test that used it.
- No `PROPOSE:` and no `BLOCKED:`. Nothing outside the 5 files was touched.
- Bookkeeping: the previous attempt's branch was replaced as the Git section asks. Its
  commit `9e5fa5074` is still in this worktree's object store (reflog) if the triage
  needs it; its task file was the older revision, and the task file committed here is
  the one the runner installed, unmodified above this report.
