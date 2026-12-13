---
id: WP-1081
title: AiJobRecord gains a results map - a job's named answers stored as <result> children of <job>
phase: C
status: ready
depends_on: [WP-1016]
estimate_agent_hours: 0.75
human_review: none
touches: [include/AiJobRecords.h, src/core/AiJobRecords.cpp, tests/src/core/AiJobRecordsTest.cpp]
---

## Context - why this exists
The copilot has to be able to answer "what key is this?" from the project file alone. WP-1016 put the AI job records
of a project into `<aidata>` as `<job>` elements with `aiJobRecords()` / `findAiJobRecord()` / `addAiJobRecord()` /
`removeAiJobRecord()`, but a record can only say *which job ran and which files it wrote* - it cannot say what the job
found out. This package adds exactly that: one more member of `AiJobRecord`, a map of name -> value ("key" ->
"A minor", "bpm" -> "120.5", "mode" -> "ionian"), stored as one `<result name=".." value=".."/>` child of the
`<job>`. It is deliberately open-ended: no schema, no known result names, no interpretation. Nothing calls it yet -
the analysis jobs that fill it and the copilot that reads it come later. No CLI, no GUI, no network, no sidecar call
here.

Existing code this package reuses (read it first, do not reimplement or change it): `include/AiJobRecords.h` and
`src/core/AiJobRecords.cpp` (WP-1016) - the `AiJobRecord` struct, its private helpers `jobElements()`,
`recordFromElement()` and `elementForRecord()`, and the validation chain in `addAiJobRecord()`; `Song::aiData()` /
`Song::setAiData()` (WP-1002), which keep the whole `<aidata>` element verbatim through load and save;
`tests/src/core/AiJobRecordsTest.cpp` (WP-1016), whose helpers `writeProject()`, `recordList()`, `storedIds()`,
`jobElementById()`, `nodesEqual()`, `fullRecord()`, `minimalRecord()`, `richAiDataXml()` and `badCreatedError()` you
should call from your new slots. `lmms resave <in> <out>` (on `main`) runs a project through exactly this load + save
path from the command line.

What actually exists on `main` (measured by running it - check for yourself, do not take this file's word for it):
- The save path does not know the word `result` and does not care: `lmms resave` of a project whose `<job>` holds
  `<result>` children writes every one of them back **verbatim** - document order kept (NOT sorted), two children of
  the same name both kept, a child with no `value` attribute still without one, a child with `value=""` still with
  `value=""`, and a `<result>` nested inside `<params>` still inside `<params>`. `<aidata>` stays the last child of
  `<song>`; **attributes of every element are reordered** and the XML is re-indented, so never compare raw XML text or
  attribute order - compare what the XML says (one exception, stated under Acceptance: a whole file that must not
  change at all).
- `QMap<QString, QString>` iterates in its own key order, which is the UTF-16 code-unit order: `Beta` sorts before
  `alpha`, `" "` (a single space) before everything, and `tést` after `key`. It cannot hold two entries with the same
  name.
- `QDomElement::setAttribute("value", "")` is written by LMMS's project writer as `value=""`, and reading such an
  element back gives an empty string - an empty attribute is NOT the same as a missing one in the file, but both read
  as `""` through `attribute()`.
- `QCOMPARE(map, other_map)` compiles and works for `QMap<QString, QString>`, but writing `QMap<QString, QString>()`
  *inside* a `QCOMPARE`/`QVERIFY` macro does not compile - the comma of the template arguments is read as a macro
  argument separator. Use a named local variable instead.

## Spec - normative (this task file is the contract)

### Files (these 3 source files, plus the task file; stage no others)
- `include/AiJobRecords.h` - the one new struct member below and the `#include <QMap>` it needs. No new function, no
  changed signature, no other new member.
- `src/core/AiJobRecords.cpp` - writing, reading and validating `results`. Nothing else in this file changes: the
  other members, the other validation rules and their order, `<job>` placement, replacement of a repeated id, the
  verbatim keeping of unknown parts and the "no file is written" rule all stay exactly as they are.
- `tests/src/core/AiJobRecordsTest.cpp` - **purely additive**: the four new slots named below and any new private
  helper or fixture function you need. Do not change or delete a single line that is already in that file - the
  existing slots are the backward-compatibility proof, and the check verifies the file is additive and that every
  existing slot still passes.
(+ `TASKS/WP-1081-aijobrecord-optional-result-map.md` with the Handoff report filled.)

### Interface (exact)
```cpp
struct AiJobRecord
{
	QString id;
	QString kind;
	QString backend;
	QString modelVersion;
	QString created;
	QString sourceFile;
	QStringList outputFiles;
	QMap<QString, QString> results;
};
```
`results` is the LAST member, declared exactly as `QMap<QString, QString> results;`, and `include/AiJobRecords.h`
gains `#include <QMap>`. Nothing else is added to the header: the four `LMMS_EXPORT` functions keep their signatures
and there are still exactly four of them. A `QMap` is sorted by its key, so `results` is sorted by result name
(`QMap`'s own order: the UTF-16 code-unit order of the name), and one name has at most one value.

### The XML form (what is written, exactly)
One entry of `results` is one `<result>` element that is a **direct child** of the `<job>`, **after every `<out>`
child** of that `<job>`, in the map's key order:
```xml
<job id="j9" kind="key-detect" created="2026-01-02T03:04:05Z">
  <out file="stems/bass.wav"/>
  <out file="stems/drums.wav"/>
  <result name="Beta" value="one &amp; two"/>
  <result name="alpha" value="A minor"/>
  <result name="bpm" value=""/>
  <result name="zeta" value="9"/>
</job>
```
- The `name` and the `value` attribute are **both always written**, even when the value is empty (`value=""`); an empty
  value never leaves the `value` attribute out. No attribute besides `name` and `value` is ever written on a
  `<result>`, and no text or child element is written inside one.
- Names and values are stored **verbatim**: no trimming, no case folding, no escaping beyond what XML itself needs, no
  restriction on the characters (a name of one space and a name with `é` in it are stored as given).
- **An empty `results` map writes no `<result>` element at all.** A record whose `results` is empty produces the very
  same `<job>` element - same attributes, same children, same order - as it does today, so every record stored by
  today's code saves byte-identically.
- A `<result>` that is not a direct child of the `<job>` (inside `<params>`, inside another `<job>`, outside
  `<aidata>`) is none of this package's business: it is never read and never touched.
- Where the record's id was already stored, the whole `<job>` element is replaced as before (WP-1016): the results
  stored under the old element are gone with it, the new ones are written, and the element keeps its position. Other
  records - their attributes, their unknown children and their own `<result>` children - are never rewritten.

### Reading (what comes back, exactly)
- `results` comes from the direct `<result>` children of the `<job>`, **wherever they stand among its children** -
  before, between or after the `<out>` children and unknown elements alike. Their document order does not matter for
  the map, which is sorted by name.
- A `<result>` whose `name` attribute is missing or empty is **skipped**: it is not in `results`, and no entry under an
  empty key is ever produced.
- The value is the `value` attribute; a `<result>` **without a `value` attribute reads as an empty string**.
- Of several direct `<result>` children with the same non-empty name, the **last one in document order wins** -
  completely: a later `<result name="mode"/>` with no `value` attribute replaces the earlier
  `<result name="mode" value="ionian"/>` with an empty value, it does not leave `ionian` standing.
- Reading never validates: a nonsense value comes back as that nonsense value, and reading changes nothing at all -
  no element is created, changed, reordered or removed.
- A project of the old shape - no `<result>` child anywhere - loads with an **empty map** for every record.
- `aiJobRecords()`, `findAiJobRecord()` and `removeAiJobRecord()` otherwise behave exactly as specified in WP-1016.

### Validation (the existing chain, one rule appended; `*error` is set to the string shown, with no full stop)
The five existing rules and the output-file rule keep their order - `no song`, `job id must not be empty`, `job id
may only contain letters, digits, '.', '-' and '_'`, `job kind must not be empty`, `job created must be an ISO 8601
UTC time, YYYY-MM-DDTHH:MM:SSZ`, `job output file N must not be empty` - and then, **after the output files**, a
sixth:
1. any key of `results` is empty: `job result name must not be empty`

So a record that has both an empty output-file entry and an empty result name reports
`job output file 2 must not be empty`, and one with an invalid `created` reports the `created` error: the new rule is
the last one checked. On rejection: return false, report through `*error`, and change **nothing at all** - no
`<aidata>` is created, the stored records and the rest of `<aidata>` are exactly as before. On success `*error` is
left unchanged. No other rule about results exists: a name that is only whitespace, a name with any other character
in it, an empty value, and a large number of entries are all accepted.

### Your own test (named cases required)
`tests/src/core/AiJobRecordsTest.cpp` must contain slots named exactly
`results_survive_a_save_and_a_reload_of_a_real_project`,
`empty_results_write_no_result_element`,
`duplicate_result_names_the_last_one_wins` and
`an_empty_result_name_is_rejected_with_its_error`, and each must assert what its name says. Cover at least: a record
with several `<out>` children and results inserted in a scrambled order, saved with `saveProjectFile()` into a real
project file and loaded again from it, with every result of every record reading back identically and the saved file
holding the `<result>` children after the `<out>` children in name order (`value=""` written for an empty value); the
two ends of the range - an empty map writes no `<result>` element anywhere and leaves the `<job>` element's attribute
and child counts exactly as today, one entry writes exactly one element; a hand-written fixture whose `<result>`
children stand before, between and after the other children, among them two nameless ones, one with no `value`
attribute, one with an explicitly empty value, and two pairs sharing a name in the opposite order (`key` without a
value then `key` with one, `mode` with one then `mode` without) - the last of each pair wins, and the nameless ones
are not in the map; and the exact rejection string of the new rule, including a project that already holds records
(nothing changes there), the order against the output-file and `created` rules, and that a whitespace-only name and
an empty value are accepted.

## Acceptance criteria
- [x] A record with two output files and four results inserted in a scrambled order is written with exactly four
      `<result name=".." value=".."/>` children, after both `<out>` children, in name order, with `value=""` for the
      empty one; every member of `results` reads back unchanged.
- [x] `results` added to a loaded song, saved with `saveProjectFile()` and loaded from that file again: identical maps
      for every record, and the saved file holds the results in the same place.
- [x] A record with an empty `results` map leaves the `<job>` element exactly as it is today - no `<result>` child,
      the same attribute count and the same children - and one entry gives exactly one `<result>` child.
- [x] `lmms resave` of a project file whose `<job>` holds the messy `<result>` children described under Reading
      keeps every one of them verbatim: same document order (not sorted), both children of a repeated name, the child
      with no `value` attribute still without one, the one with `value=""` still with it, and the one nested in
      `<params>` still nested; `<aidata>` still the last child of `<song>`.
- [x] `lmms resave` of a project file holding old-style `<job>` records (no `<result>` anywhere) writes a file
      **byte-identical** to the same command run at the base commit - `diff` the two output files, no output - and
      gains no `<result>` element.
- [x] Reading: a `<result>` before, between or after the `<out>` children is read; a nameless one is skipped and no
      empty key appears; a missing `value` attribute gives `""`; of two children sharing a name the last one wins,
      including winning with an empty value over a non-empty one; a `<result>` nested in `<params>` is never read and
      stays in the file; a project with no `<result>` gives empty maps.
- [x] An empty result name reports exactly `job result name must not be empty`, after the output-file rule and after
      the `created` rule, and stores nothing (a song without `<aidata>` still has none; an existing `<aidata>` is
      unchanged); `*error` is unchanged after a successful add.
- [x] Replacing a record by its id replaces its results as a whole (the old ones are gone, the new ones are there,
      the element keeps its position), and the `<result>` children of records with another id are untouched.
- [x] Every existing slot of `AiJobRecordsTest` still passes unchanged, the test file is purely additive, the build is
      warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Everything except the 3 files above: no `main.cpp`/CLI, no GUI, no widget, no change to `Song`, `DataFile`,
  `src/core/CMakeLists.txt`, `tests/CMakeLists.txt` or any other file.
- No known or reserved result names, no schema or version attribute, no validation of what a result name or value
  contains, no unit handling, no parsing of a value (a value is a string, always).
- No change to how `<job>` elements are placed, replaced or removed, to the other validation rules or their order, to
  the verbatim keeping of unknown content, or to `isModified()` and the "no file is written" rule.
- No sorting by hand, no `QHash`/`std::map`/`QList` of pairs instead of the `QMap`, no separate accessor or setter for
  results, no signal, no undo command, no migration of old projects (they simply load with an empty map).
- Do not change LMMS's writer behaviour (the attribute reordering, the re-indenting, `cleanMetaNodes` dropping
  elements marked `metadata="1"`): accept what the existing save path does.

## Git
- Branch `wp-1081-aijobrecord-result-map` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1081: AiJobRecord results - a job's named answers as <result> children of <job>`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1081-aijobrecord-optional-result-map.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1081-aijobrecord-result-map`, cut from the integration HEAD `1eb16e94b` (main was not switched to). One
commit, no push, no merge. Only the three source files of this package and this task file are staged.

### What was written
- `include/AiJobRecords.h` - `#include <QMap>` and `QMap<QString, QString> results;` as the last member, plus the
  struct's own comment. No new function, no changed signature, no other new member:
  `grep -c LMMS_EXPORT include/AiJobRecords.h` -> `4`.
- `src/core/AiJobRecords.cpp` - `recordFromElement()` now also walks the direct `<result>` children of a `<job>`
  wherever they stand (a missing or empty `name` is skipped; `QMap::insert()` makes the last child of a repeated name
  win, an absent `value` attribute included; a missing `value` reads as `""`). `elementForRecord()` writes one
  `<result name=".." value=".."/>` per entry, after every `<out>`, in `QMap`'s own name order, both attributes always
  written (an empty value as `value=""`), and nothing at all for an empty map. `addAiJobRecord()` gained the sixth
  rule, appended after the output-file rule: an empty key of `results` reports
  `job result name must not be empty`. Nothing else in the file changed.
- `tests/src/core/AiJobRecordsTest.cpp` - purely additive: the four required slots plus the private helpers
  `resultAiDataXml()`, `messyResults()`, `messyResultsEmpty()`, `fourResultsRecord()`, `verbatimResultsRecord()`,
  `verbatimResultsNames()`, `verbatimResultsValues()`, `verbatimNameWithAccent()`, `verbatimValueWithAccent()`,
  `resultElements()`, `resultElementCount()`, `childTags()` and `assertWrittenResults()`.

```
$ git diff --numstat
8	3	include/AiJobRecords.h
40	3	src/core/AiJobRecords.cpp
569	0	tests/src/core/AiJobRecordsTest.cpp

$ git show HEAD:tests/src/core/AiJobRecordsTest.cpp > /tmp/base_test.cpp
$ diff /tmp/base_test.cpp tests/src/core/AiJobRecordsTest.cpp | grep -c '^<'   # lines of the old file gone
0
$ diff /tmp/base_test.cpp tests/src/core/AiJobRecordsTest.cpp | grep -c '^>'   # lines added
569
```

### Build and unit tests
The base commit was built into its own dir first (`build/wp1081-base`, unmodified tree) because criterion 5 compares
against `resave` output of that binary; the package was then built into `build/wp1081-new`.

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/wp1081-new" | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1081-aijobrecord-optional-result-map/build/wp1081-new
$ grep -E "tests passed|Total Test time" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 55
Total Test time (real) =  21.07 sec
$ echo "warnings other than the pre-existing locale ones:"
$ grep -i warning "$B/lz_build.log" | grep -v "dropping duplicate messages"
$                                 # no output - the only two warning lines the log holds are the lrelease
$                                 # "dropping duplicate messages" ones for data/locale/bs.qm and sr.qm, which
$                                 # the build of the unmodified base tree logs identically:
$ grep -ci warning build/wp1081-base/lz_build.log; grep -ci warning build/wp1081-new/lz_build.log
2
2
```

The 13 existing slots plus the 4 new ones:

```
$ export QT_QPA_PLATFORM=offscreen
$ "$B/tests/AiJobRecordsTest" | grep -E '^(PASS|FAIL|Totals)'
PASS   : AiJobRecordsTest::initTestCase()
PASS   : AiJobRecordsTest::adding_a_record_creates_it_and_lists_it_back()
PASS   : AiJobRecordsTest::a_second_record_with_the_same_id_replaces_the_first()
PASS   : AiJobRecordsTest::unknown_parts_of_aidata_survive_add_and_remove()
PASS   : AiJobRecordsTest::bad_records_are_rejected_with_their_error()
PASS   : AiJobRecordsTest::removing_a_record_leaves_the_others()
PASS   : AiJobRecordsTest::reading_a_stored_job_gives_what_is_stored()
PASS   : AiJobRecordsTest::a_job_that_is_not_a_direct_child_is_never_a_record()
PASS   : AiJobRecordsTest::accepted_and_rejected_created_values()
PASS   : AiJobRecordsTest::null_songs_and_empty_ids_do_nothing()
PASS   : AiJobRecordsTest::records_survive_a_save_and_a_reload()
PASS   : AiJobRecordsTest::adding_and_removing_change_nothing_on_disk_or_in_the_song()
PASS   : AiJobRecordsTest::results_survive_a_save_and_a_reload_of_a_real_project()
PASS   : AiJobRecordsTest::empty_results_write_no_result_element()
PASS   : AiJobRecordsTest::duplicate_result_names_the_last_one_wins()
PASS   : AiJobRecordsTest::an_empty_result_name_is_rejected_with_its_error()
PASS   : AiJobRecordsTest::cleanupTestCase()
Totals: 17 passed, 0 failed, 0 skipped, 0 blacklisted, 1559ms
```

### The criteria, and where each one is proven
1. **four results after two `<out>`, scrambled insert order** - `results_survive_a_save_and_a_reload_of_a_real_project`:
   `fourResultsRecord()` inserts `zeta`, `bpm`, `alpha`, `Beta`; the slot asserts
   `childTags(job) == (out, out, result, result, result, result)` and, through `assertWrittenResults()`, the names in
   `QMap` order `Beta, alpha, bpm, zeta` with values `one & two, A minor, "", 9`, `hasAttribute("value")` true for the
   empty one, exactly 2 attributes and no children per element - on the stored element, on the element parsed out of
   the saved file, and again after loading that file.
2. **save with `saveProjectFile()` and reload** - same slot: `QCOMPARE(before.at(i).results, after.at(i).results)` for
   every one of the 4 records, `nodesEqual(stored, savedAiData, true)` for the whole `<aidata>`, and the position
   re-checked in the reloaded file. Verbatim names and values (a name of one space, `a&b<c"d`, `tést`) are asserted on
   the saved file's attributes as well.
3. **empty map writes no element; one entry writes one** - `empty_results_write_no_result_element`: 6 attributes /
   2 `<out>` children for the full record and 3 attributes / 0 children for the minimal one (the counts the WP-1016
   slot asserts), `resultElementCount(...) == 0` in the saved file, every reloaded record with an empty map; then
   `childTags(oneJob) == (out, result)` and `resultElementCount(...) == 1`.
4. **`resave` keeps the messy children verbatim** - CLI, `messy_results.mmp` is `Empty.mpt` with exactly the XML of
   `resultAiDataXml()` inserted before `</song>`:
```
$ "$B/lmms" resave <tmp>/messy_results.mmp <tmp>/messy_results_new.mmp
Saved <tmp>/messy_results_new.mmp
$ python3 -I <tmp>/dump_aidata.py <tmp>/messy_results_new.mmp      # document order, attributes as written
last child of <song>: aidata
<aidata> attributes: [('version', '1')]
  job kind="key-detect" created="2026-01-02T03:04:05Z" id="messy"
    result name="aaa-before" value="first"
    out file="notes/a.mid"
    result name="mid" value="between the outs"
    result name="mode" value="ionian"
    params tempo="120"
      result name="nested" value="not a result"
    result value="no name at all"
    result name="" value="an empty name"
    result name="key"
    out file="notes/b.mid"
    result name="key" value="A minor"
    result name="mode"
    result name="empty value" value=""
    unknown tag="keep"
    result name="zzz-after" value="last"
    job kind="decoy" created="2020-01-01T00:00:00Z" id="in_job"
      result name="inside_a_decoy" value="no"
  job kind="stem-split" created="2026-01-03T00:00:00Z" id="plain"
    out file="stems/bass.wav"
$ # the same script over the file the base binary wrote, and over the file this build wrote
$ python3 -I <tmp>/dump_aidata.py <tmp>/messy_results_base.mmp > <tmp>/dump_base.txt
$ python3 -I <tmp>/dump_aidata.py <tmp>/messy_results_new.mmp  > <tmp>/dump_new.txt
$ diff <tmp>/dump_base.txt <tmp>/dump_new.txt
$                                                            # no output - the two trees are the same
```
   Unsorted document order, both children of `key` and of `mode`, `<result name="key"/>` still without a `value`
   attribute, `<result name="empty value" value=""/>` still with it, the one inside `<params>` still inside `<params>`,
   and `<aidata>` still the last child of `<song>`.
5. **byte-identical to the base commit for old-style records** - `old_shape.mmp` holds the WP-1016 rich fixture, no
   `<result>` anywhere; resaved once with `build/wp1081-base/lmms` (the unmodified HEAD tree) and once with
   `build/wp1081-new/lmms`:
```
$ diff <tmp>/old_shape_base.mmp <tmp>/old_shape_new.mmp
$                                                                  # no output
$ cmp <tmp>/old_shape_base.mmp <tmp>/old_shape_new.mmp && echo identical
identical (3420 bytes both)
$ grep -c "<result" <tmp>/old_shape_new.mmp
0
```
6. **reading** - `duplicate_result_names_the_last_one_wins`: the ten direct children are asserted to be where the
   fixture put them, `aaa-before` / `mid` / `zzz-after` show a result read before, between and after the `<out>`
   children; `written.at(5)` has no `value` attribute while `written.at(6)` carries `A minor` (so the later `key`
   won), `written.at(2)` carries `ionian` while `written.at(7)` has no `value` attribute and the map's `mode` is `""`
   and `contains("mode")` (the later one won with an empty value); `results.size() == 6`, `!contains(QString())` and
   no empty key in the whole map; `!contains("nested")`, `!contains("inside_a_decoy")` while both are still in the
   file (`resultElementCount(messyJob) == 12`); the record without any child gives an empty map; and
   `nodesEqual(before, song->aiData())` after reading.
7. **the new rule** - `an_empty_result_name_is_rejected_with_its_error`: exactly `job result name must not be empty`;
   a record breaking the output-file rule as well reports `job output file 2 must not be empty` first and only then the
   name, an invalid `created` reports `badCreatedError()`, and the id / id-character / kind rules still win; after
   every rejection `song->aiData()` is still null, and in a project that holds records `nodesEqual(before, ...)` and
   the ids, the count and the 12 `<result>` elements are unchanged; `error` still holds `"untouched"` after a
   successful add; a name of one space, a name of `" "` + U+00A0, `key?`, an empty value and 50 entries are all accepted (54 read
   back, every one written with both attributes).
8. **replacement by id** - end of `results_survive_a_save_and_a_reload_of_a_real_project`: replacing `j9` (4 results)
   with `minimalRecord("j9")` plus `key -> C major` gives `replaced->results == {key: C major}`, `size() == 1`,
   `childTags(...) == (result)`, the same `elementIndex` and the same `storedIds`, while `nodesEqual` holds unchanged
   for the `messy` and `j-verbatim` elements (`messy` still holding its 10 direct results) and `j-verbatim`'s map
   identical.
9. **existing slots, additive file, clean build, all tests** - the `PASS` list and `Totals: 17 passed, 0 failed`
   above, `removed=0 / added=569` above, and `100% tests passed, 0 tests failed out of 55`.

### Notes
- The first test build failed to compile (`idsBefore << "accepted"` on a `const QStringList`) and the second ran with
  four of the new slots failing - `recordFromElement()` had the writing rule and the comment but not the reading loop
  yet. Both were my own defects, fixed before the run whose output is above; no existing slot ever failed, and no test
  was weakened or skipped on the way.
- A `QMap` cannot hold two entries with the same name, so the empty-name rule can fire at most once per record; the
  iteration is still written as a loop so it reads as "any key of `results`".
- `QMap<QString, QString>()` inside a `QCOMPARE` does not compile, as the task file says - the empty map is compared
  through the named helper `messyResultsEmpty()`.

PROPOSE: `AiJobRecordsTest`'s existing helper `recordsEqual()` still compares the WP-1016 members only, because this
package may not touch a line of that file; the four new slots therefore compare `results` explicitly
(`QCOMPARE(a.results, b.results)`). A later package may want to fold `results` into `recordsEqual()` so that every
existing comparison covers it too - that would edit an existing line, so not here.

PROPOSE: `lz_build.sh --test` prints only the build dir when everything passed; the ctest summary lives in
`$B/lz_build.log`. Printing the `100% tests passed` line on success would make the evidence one command instead of
two.

Working tree at the end: everything committed on `wp-1081-aijobrecord-result-map`, `git status` clean (the build dirs
under `build/` are git-ignored).
