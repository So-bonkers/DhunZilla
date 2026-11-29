---
id: WP-1016
title: aiJobRecords() - typed AI job records on top of the project's <aidata> element
phase: A
status: ready
depends_on: []
estimate_agent_hours: 1.5
human_review: none
touches: [include/AiJobRecords.h, src/core/AiJobRecords.cpp, src/core/CMakeLists.txt, tests/src/core/AiJobRecordsTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` section 2 ("Where AI data lives", v1) wants the AI artifacts of a project - which job ran, with
which backend and model version, over which source file, producing which outputs - stored in the project file itself.
WP-1002 put the `<aidata>` element there: `Song` keeps that element verbatim through load and save and exposes
`Song::aiData()` / `Song::setAiData()`. This package is the layer on top of those two functions: one `<job>` record
per AI job, add / list / find / remove, with validation. Nothing calls it yet - the sidecar job code, the CLI and the
GUI come later and will use exactly these functions. No CLI, no GUI, no network, no sidecar call here.

Existing code this package reuses (read it first, do not reimplement or change it): `Song::aiData()` and
`Song::setAiData()` (`include/Song.h`, `src/core/Song.cpp`) - `aiData()` gives a **detached deep copy** owned by the
song's own document (valid until the next `setAiData`, load or `clearProject`), null when the project has none;
`setAiData()` stores a deep copy, accepts only the tag `aidata` (or a null element, which clears), and leaves
`isModified()` alone. `Song::loadProject` / `Song::saveProjectFile` keep `<aidata>` verbatim as the last child of
`<song>`. Test style: `tests/src/core/AiDataTest.cpp` and `tests/src/tracks/AutomationTrackTest.cpp`
(`Engine::init(true)` in `initTestCase`, `Engine::destroy()` in `cleanupTestCase`, project files written into a
`QTemporaryDir`). Header style: `include/StemBundle.h` (GPL header, include guard, `LMMS_EXPORT`).
`lmms resave <in> <out>` (on `main`) runs a project through exactly this load + save path from the command line.

What actually exists on `main` (measured by running it - check for yourself, do not take this file's word for it):
- `lmms resave` of a project whose `<song>` has an `<aidata>` writes it back unchanged as the last child of `<song>`:
  unknown attributes, unknown child elements at any depth, CDATA sections (still CDATA) and comments all survive.
  The writer **reorders attributes** and re-indents, so never compare raw XML text or attribute order - compare what
  the XML says. Two `resave` runs in a row leave `<aidata>` identical.
- `DataFile::write()` calls `cleanMetaNodes()`, which deletes **any element carrying a truthy `metadata` attribute**,
  at any depth - inside `<aidata>` too (measured: an `<ephemeral metadata="1">` child of `<aidata>` is gone after one
  `resave`). That is LMMS's existing behaviour; accept it, do not work around it.
- An `<aidata>` element (and anything nested in it) does not disturb loading: `Song::loadProject` only reads the
  children it knows, and WP-1008 made the track-counting loop step past unknown children of `<trackcontainer>`.
  Keep that rule in your fixtures: `<trackcontainer>` gets only `<track>` children.
- `aiData()` of a song whose project has no `<aidata>` is a null element; `setAiData()` of a `QDomElement` created in
  any document works, so a fresh `<aidata>` you build yourself can be handed straight to it.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/AiJobRecords.h` (new) - the struct and the four functions below, in `namespace lmms`, include guard
  `LMMS_AI_JOB_RECORDS_H`, GPL header like `include/StemBundle.h`. Forward-declare `class Song;` and include
  `"lmms_export.h"`, `<optional>`, `<vector>`, `<QString>` and `<QStringList>`.
- `src/core/AiJobRecords.cpp` (new) - the implementation. No GUI header may be included here.
- `src/core/CMakeLists.txt` - ONE added line `	core/AiJobRecords.cpp`, keeping that list in its existing sorted
  order. Add nothing else, change nothing else.
- `tests/src/core/AiJobRecordsTest.cpp` (new) - QtTest class `AiJobRecordsTest`,
  `QTEST_GUILESS_MAIN( AiJobRecordsTest )`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/AiJobRecordsTest.cpp`, keeping that list in its existing sorted
  order.
(+ `TASKS/WP-1016-ai-provenance-records-aidata.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

class Song;

struct AiJobRecord
{
	QString id;
	QString kind;
	QString backend;
	QString modelVersion;
	QString created;
	QString sourceFile;
	QStringList outputFiles;
};

LMMS_EXPORT std::vector<AiJobRecord> aiJobRecords( const Song* song );
LMMS_EXPORT std::optional<AiJobRecord> findAiJobRecord( const Song* song, const QString& id );
LMMS_EXPORT bool addAiJobRecord( Song* song, const AiJobRecord& record, QString* error );
LMMS_EXPORT bool removeAiJobRecord( Song* song, const QString& id );

} // namespace lmms
```
Plain data: exactly those seven members with those names and types. `id`, `kind` and `created` describe the record,
`backend`, `modelVersion` and `sourceFile` are optional (empty means "not recorded"), and `outputFiles` may be empty.
All four functions work through `Song::aiData()` / `Song::setAiData()` only - do not touch `Song`, `DataFile` or any
other class, and do not read or write any file. The error text is **returned**, never printed or logged: no output
stream (`cout`, `cerr`, `clog`, `stdout`, `stderr`, `printf`, `fprintf`, `puts`) and no logging (`qDebug`, `qInfo`,
`qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`) in the new core file - and do not
name any of those functions there either, not even in a comment.

### The XML form (what is stored, exactly)
One record is one `<job>` element that is a **direct child** of `<aidata>`:
```xml
<aidata>
  <job id="j9" kind="stem-split" backend="demucs" model="htdemucs" created="2026-01-02T03:04:05Z"
       source="/songs/in.wav">
    <out file="stems/bass.wav"/>
    <out file="stems/drums.wav"/>
  </job>
</aidata>
```
- Attributes `id`, `kind` and `created` are always written. `backend`, `model` (the `modelVersion` member) and
  `source` (the `sourceFile` member) are written **only when the member is not empty**; an empty one leaves no
  attribute at all - do not write `backend=""`.
- `outputFiles` becomes one `<out file="...">` child per entry, in the order of the list. No other children are
  written, and no attribute is ever written on `<out>` besides `file`.
- File names (`sourceFile`, every `outputFiles` entry) are stored **verbatim**: no path resolution, no existence
  check, no canonicalization, no separator translation, no conversion to or from a relative path. A path that does
  not exist is stored exactly as given.
- A `<job>` at any deeper place (inside `<stems>`, inside another `<job>`, outside `<aidata>`) is **not** a record:
  it is never listed, never found, never removed and never touched.
- When the song has no `<aidata>` at all, adding a record creates one: an `aidata` element with **no attributes**.
  An existing `<aidata>` is reused with all of its attributes.

### Reading (`aiJobRecords`, `findAiJobRecord`)
- `aiJobRecords( song )` returns the records of the direct `<job>` children of `<aidata>`, **in document order**.
- `findAiJobRecord( song, id )` returns the **first** direct `<job>` child whose `id` attribute equals `id`.
- Ids are compared **exactly**, case sensitive: with both `J1` and `j1` stored, `findAiJobRecord( song, "j1" )`
  gives the `j1` record, and `removeAiJobRecord( song, "j1" )` removes only that one.
- A `<job>` whose `id` attribute is missing or empty is no record: it is not listed, never found, and stays in the
  file untouched.
- Reading never validates. Every other attribute is taken as stored - `kind`, `backend`, `model`, `created` and
  `source` come back exactly as they are written, a missing attribute as an empty string, and one stored with a
  nonsense value (say `created="yesterday"`) comes back as that nonsense value.
- `outputFiles` comes from the direct `<out>` children of the `<job>`, in document order; an `<out>` whose `file`
  attribute is missing or empty is skipped, and `<out>` elements deeper inside the record are ignored. Any other
  child element of a `<job>` is ignored when reading and **kept verbatim** when saving.
- Reading changes nothing: no element is created, changed or removed, and `<aidata>` and its content are untouched.

### Adding (`addAiJobRecord`)
1. Validate first (see below). On rejection: return false, report through `*error`, and change **nothing at all** -
   no `<aidata>` is created, the stored records and the rest of `<aidata>` are exactly as before.
2. On success the record is stored as described above:
   - no direct `<job>` child has that `id` yet: the new element goes **after every already stored child** of
     `<aidata>` (also after unknown children such as `<stems>`);
   - one already has that `id`: the new element **replaces it where it stands** - the position among the children of
     `<aidata>` does not change - and **every later** direct `<job>` child with the same id is removed, so afterwards
     that id occurs exactly once;
   - a replacement is a whole new element: attributes and children the record does not carry (an `extra="yes"`
     attribute, a nested `<params tempo="120"/>`) are gone from it. Records whose id differs are never rewritten:
     their unknown attributes and unknown children stay.
3. Everything this package does not know about stays verbatim: the attributes of `<aidata>` and every child element
   of `<aidata>` that is not a `<job>` it replaced - nested elements, text, CDATA sections (still CDATA) and comments
   included.
4. `addAiJobRecord` never changes `isModified()`, never re-sorts records and never writes a file itself.

### Removing (`removeAiJobRecord`)
Removes **every** direct `<job>` child of `<aidata>` whose `id` attribute equals `id` exactly, returns true if it
removed at least one, false if none matched (including when the project has no `<aidata>`). An empty `id` removes
nothing and returns false. Nothing else changes - unknown children and the other records stay where they are, and
a `<job>` without an id is never removed. Removing the last record leaves the now record-less `<aidata>` element
there (it is never deleted, and a later add reuses it). Removing does not change `isModified()` either.

### Validation (first problem wins, in exactly this order; `*error` is set to the string shown, with no full stop)
1. `song` is null: `no song`
2. `id` is empty: `job id must not be empty`
3. `id` contains anything but ASCII letters, digits, `.` `-` and `_` (so `j 1`, ` j1`, `j1é` and `j/1` are all
   rejected): `job id may only contain letters, digits, '.', '-' and '_'`
4. `kind` is empty: `job kind must not be empty`
5. `created` is not a valid time (see below): `job created must be an ISO 8601 UTC time, YYYY-MM-DDTHH:MM:SSZ`
6. any `outputFiles` entry is empty, reported by its **1-based** position in the list: `job output file 2 must not be empty`
No other rule is checked: a duplicate id is not an error (it is a replacement), the same output file listed twice is
not an error, and `backend`, `modelVersion` and `sourceFile` may be empty. `*error` is left unchanged on success.

`created` must be exactly `YYYY-MM-DDTHH:MM:SSZ` - four-digit year, two digits each for month, day, hour, minute and
second, `T` between date and time, and a final `Z` - and it must name a real moment: the calendar date must exist
(`2026-02-30` and `2026-13-01` do not, `2024-02-29` does, and the year must be `0001` or later), the hour is 00-23,
the minute and second 00-59. Rejected: `yesterday`, the empty string, `2026-01-02T03:04:05` (no `Z`),
`2026-01-02t03:04:05Z` (lower-case `t`), `2026-01-02T03:04:05z` (lower-case `z`),
`2026-01-02T03:04:05.5Z` (milliseconds), `2026-1-2T03:04:05Z` (short fields) and `2026-01-02T24:00:00Z`.
Accepted: `2026-01-02T03:04:05Z`, `2026-02-28T23:59:59Z`, `2024-02-29T00:00:00Z` and `9999-12-31T23:59:59Z`.

### Null and empty arguments
`aiJobRecords( nullptr )` returns an empty result; `findAiJobRecord( nullptr, id )` and
`findAiJobRecord( song, "" )` return no record; `removeAiJobRecord( nullptr, id )` and
`removeAiJobRecord( song, "" )` return false; `addAiJobRecord( nullptr, record, &error )` returns false with
`no song` - and that check comes first, before any record validation. A song whose project has no `<aidata>` simply
has no records: listing is empty, finding gives nothing, removing gives false and nothing is created.

### Your own test (named cases required)
`tests/src/core/AiJobRecordsTest.cpp` must contain slots named exactly
`adding_a_record_creates_it_and_lists_it_back`,
`a_second_record_with_the_same_id_replaces_the_first`,
`unknown_parts_of_aidata_survive_add_and_remove`,
`bad_records_are_rejected_with_their_error` and
`removing_a_record_leaves_the_others`, and each must assert what its name says. Cover at least: every field of a
record written and read back, `outputFiles` in order; a `<job>` with empty optional members storing no attribute for
them; the replacement keeping its position among the `<job>` elements while records with other ids are untouched;
unknown attributes of `<aidata>`, an unknown child element of `<aidata>`, an unknown child element *inside* an
untouched `<job>`, a CDATA section and a comment - all identical after an add and a remove; the error string of each
validation rule; a song with no `<aidata>`; and removing one of several records, including two records that share an
id. Load your fixtures through `Engine::getSong()->loadProject()` and, for the round trip, save with
`saveProjectFile()` and load the saved file again. Close a fixture file before loading it (`QFile` buffers).

## Acceptance criteria
- [ ] Adding a full record to a song without `<aidata>` creates `<aidata>` (no attributes) with one `<job>` carrying
      `id`, `kind`, `backend`, `model`, `created` and `source` and one `<out file="...">` per output file, in order;
      `aiJobRecords()` reads every member back unchanged, in document order.
- [ ] A record with empty `backend`, `modelVersion` and `sourceFile` writes no `backend`, `model` or `source`
      attribute; reading a `<job>` with a missing or nonsense attribute gives that member empty or verbatim, and the
      record is still listed.
- [ ] A second `addAiJobRecord` with an id already stored keeps the number of records and the position of that
      `<job>`, replaces its whole element (an `extra` attribute and a nested unknown element of it are gone), and
      leaves the other records untouched; three stored records with the same id end up as exactly one, at the
      position of the first.
- [ ] Unknown attributes of `<aidata>`, an unknown child element of `<aidata>`, an unknown child of an untouched
      `<job>`, a CDATA section and a comment are all still there and equal after an add and a remove; a new record
      is the last child of `<aidata>`, after the unknown children.
- [ ] `<job>` elements that are not direct children of `<aidata>` are neither listed, found nor removed, and stay in
      the file; a `<job>` without an `id` is not listed but stays in the file.
- [ ] Each validation rule reports exactly its string above, in that order, on a record that breaks several rules at
      once; `*error` is unchanged after a successful add; a rejected record changes nothing (a song without
      `<aidata>` still has none).
- [ ] `created` boundaries: the accepted and rejected values listed above behave as stated.
- [ ] `removeAiJobRecord` removes all records of that id, is case sensitive, returns false when nothing matched or
      when `id` is empty, and leaves everything else in `<aidata>` alone.
- [ ] `addAiJobRecord` and `removeAiJobRecord` do not change `isModified()`; no file is written by these functions.
- [ ] Round trip: records added to a loaded song, saved with `saveProjectFile()` and loaded again read back
      identically; `lmms resave` of a project whose `<aidata>` holds `<job>` records in the shape above plus unknown
      children keeps every record and every unknown part (`paste` the command, the input and the `<aidata>` of the
      output).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `AiJobRecordsTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI, no GUI, no widget, no change to `Song`, `DataFile`,
  `QDomDocument` use anywhere else, and no change to `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the
  one added line each.
- No new `<aidata>` attribute, no schema/version attribute, no other element kind (`<chat>`, `<stems>`, ...), no
  interpretation of anything that is not a `<job>`.
- No sidecar call, no network, no new dependency, no file or database of its own, no timestamps generated by this
  code (`created` always comes from the caller), no UUID generation.
- No GUI list/editor, no undo command, no migration of older projects, no cleanup of duplicate ids beyond the
  replacement rule above.
- Do not change LMMS's writer behaviour (the attribute reordering, the re-indenting, `cleanMetaNodes` dropping
  elements marked `metadata="1"`): accept what the existing save path does.

## Git
- Branch `wp-1016-ai-job-records` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1016: aiJobRecords - typed AI job records in <aidata>`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1016-ai-provenance-records-aidata.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1016-ai-job-records`, off the integration base HEAD (`7d12af120`). Nothing pushed or merged.
In the pasted output below, `<worktree>` stands for this working tree and `<build>` for the build directory printed
by `lz_build.sh`; no other path is abbreviated.

### Files changed - exactly the 5 + this task file

```
$ git status --short
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1016-ai-provenance-records-aidata.md
?? include/AiJobRecords.h
?? src/core/AiJobRecords.cpp
?? tests/src/core/AiJobRecordsTest.cpp
```

`src/core/CMakeLists.txt` and `tests/CMakeLists.txt` carry exactly one added line each, in the existing sorted
position (`git diff --stat` for them: `2 files changed, 2 insertions(+)`):

```
+	core/AiJobRecords.cpp
 	core/AiSidecarClient.cpp
```
```
 	src/core/AiDataTest.cpp
+	src/core/AiJobRecordsTest.cpp
 	src/core/AiSidecarClientTest.cpp
```

### Build and unit tests - warning-free, everything passes

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<worktree>/build/lzb.aPFehC
```

```
$ grep -c "warning:" <worktree>/build/lzb.aPFehC/lz_build.log
0
```

```
      Start  2: AiJobRecordsTest
 ...
  4/20 Test  #2: AiJobRecordsTest .................   Passed    0.57 sec
 ...
100% tests passed, 0 tests failed out of 20

Total Test time (real) =  16.04 sec
```

All 20 suites (AiDataTest, AiSidecarClientTest, SongLoadTest, StemImportTest, StemResidualTest, StemBundleTest,
TimelineTest, AutomationTrackTest, SampleTrackExportTest, ProjectSummaryTest, ControlCatalogTest, AudioAnalysisTest,
AudioBufferTest, AudioEngineTeardownTest, AutomatableModelTest, ArrayVectorTest, MathTest, ProjectVersionTest,
RelativePathsTest, AiJobRecordsTest) pass. Run on its own:

```
$ <build>/tests/AiJobRecordsTest
********* Start testing of AiJobRecordsTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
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
PASS   : AiJobRecordsTest::cleanupTestCase()
Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 510ms
********* Finished testing of AiJobRecordsTest *********
```

### Acceptance criteria, one by one

Fixtures are written into a `QTemporaryDir`, loaded with `Engine::getSong()->loadProject()`, saved with
`saveProjectFile()`. Comparison is done on the parsed XML (`nodesEqual()`, attribute-order-insensitive, and
whitespace-tolerant only where the saved file is compared, because the writer re-indents) - never on raw text.

- [x] **Full record into a song without `<aidata>`** - `adding_a_record_creates_it_and_lists_it_back`: a project with
  no `<aidata>` gives `song->aiData().isNull()`; after the add `aiData().tagName() == "aidata"` with
  `attributes().count() == 0` and one `<job>`; `aiJobRecords()` returns one record with all seven members equal to
  what was passed, `outputFiles` in list order, and the stored `<job>` carries `id`, `kind`, `backend`, `model`,
  `created`, `source` plus one `<out file="...">` per output file in that order; a second record is listed after the
  first (document order).
- [x] **Empty optional members** - same slot: a record with empty `backend`, `modelVersion` and `sourceFile` yields a
  `<job>` with `attributes().count() == 3` and no `backend`/`model`/`source` attribute.
  `reading_a_stored_job_gives_what_is_stored`: the fixture `<job id="j2" created="yesterday">` is listed with
  `created == "yesterday"` and every other member empty; a missing attribute reads back empty and a nonsense one
  comes back verbatim; `<out/>` and `<out file=""/>` are skipped, the `<out>` nested in `<params>` is ignored.
- [x] **Replacement by id** - `a_second_record_with_the_same_id_replaces_the_first`, on `dupAiDataXml()` holding the
  five records `dup keep1 dup keep2 dup` (the first `dup` with `extra="yes"` and a `<params tempo="120">` child):
  adding a `minimalRecord("dup")` leaves `storedIds() == dup keep1 keep2` with `recordList().size() == 3` - exactly one
  record of that id, at the position of the first - and `*error` is still the sentinel `"untouched"`. The replacement
  is a whole new element: `attributes().count() == 3`, no `extra`, no `backend`, `firstChildElement().isNull()`.
  Records with other ids were never rewritten: `nodesEqual(jobElementById(before, "keep1"), ...("after", "keep1"))` and
  the same for `keep2`, with `keep1`'s `extra="keep"` and `<params tempo="100">` intact. Replacing the single record of
  `keep2` keeps both the record count (3) and its middle position.
- [x] **Unknown parts survive** - `unknown_parts_of_aidata_survive_add_and_remove`: the `version`/`note="drums & bass"`
  attributes of `<aidata>`, the unknown `<stems>` child (with its own decoy `<job>` inside), the `extra="yes"`
  attribute and the `<params tempo="120">` child of the untouched `<job id="j1">`, the comment (`data() == " a comment "`)
  and the CDATA section (`data() == "raw <markup> & \"quotes\" here"`, still a `QDomCDATASection`) are equal before and
  after an add and a remove (`nodesEqual`, and `nonJobChildrenEqual` for the non-`<job>` children in order); the new
  record is the last element child of `<aidata>` (`elementIndex(...) == elementCount - 1`, after the unknown `<stems>`),
  and removing it again leaves `<aidata>` equal to the fixture.
- [x] **Only direct children count** - `a_job_that_is_not_a_direct_child_is_never_a_record`: `in_stems` (inside
  `<stems>`), `in_job` (inside `<job id="j1">`) and `outside` (a `<job>` as a direct child of `<song>`, beside
  `<aidata>`) are absent from `aiJobRecords()`, `findAiJobRecord()` returns nothing for them, `removeAiJobRecord()`
  returns false for them, and all three are still in the element tree afterwards. The `<job kind="no-id">` is not
  listed (so `storedIds()` shows `""` for it) but is still there.
- [x] **Validation** - `bad_records_are_rejected_with_their_error`, each `QCOMPARE(error, ...)` on the exact string,
  on records that break several rules at once: `no song` (null song, with a record that also breaks id/kind/created),
  `job id must not be empty` (empty id), `job id may only contain letters, digits, '.', '-' and '_'`
  (`j 1`, ` j1`, `j1 `, `j/1`, `j<TAB>1`, `j1?`, `j+1`, `j` + U+00E9), `job kind must not be empty` (kind also breaks
  created and output), `job created must be an ISO 8601 UTC time, YYYY-MM-DDTHH:MM:SSZ` (created also breaks output),
  `job output file 2 must not be empty` and `job output file 1 must not be empty` (1-based). After every rejection the
  project still has no `<aidata>` (`aiData().isNull()`), and in a project that holds records
  `nodesEqual(before, song->aiData())` plus the same `storedIds()` and record count. `*error` is left unchanged on a
  successful add (sentinel `"untouched"` still there; also no rule against a stored id, a duplicated output file or
  empty optional members).
- [x] **`created` boundaries** - `accepted_and_rejected_created_values` walks the full list: accepted
  `2026-01-02T03:04:05Z`, `2026-02-28T23:59:59Z`, `2024-02-29T00:00:00Z`, `9999-12-31T23:59:59Z` (each added, found
  back with the value stored verbatim, `*error` left at its sentinel);
  rejected `yesterday`, ``, `2026-01-02T03:04:05`, `2026-01-02t03:04:05Z`, `2026-01-02T03:04:05z`,
  `2026-01-02T03:04:05.5Z`, `2026-1-2T03:04:05Z`, `2026-01-02T24:00:00Z`, `2026-01-02T03:60:05Z`,
  `2026-01-02T03:04:60Z`, `2026-02-30T00:00:00Z`, `2026-13-01T00:00:00Z`, `0000-01-01T00:00:00Z`.
- [x] **Removal** - `removing_a_record_leaves_the_others`: from `dup keep1 dup keep2 dup`, removing the middle `keep1`
  leaves `dup dup keep2 dup` with the untouched `dup` and `keep2` elements equal to before; removing `dup` then takes
  all three of them at once and leaves only `keep2` (equal, `extra="keep"` and `<params tempo="100">` included); an
  unknown id and `""` both return false with `nodesEqual` equality afterwards; in the rich fixture ids match exactly
  and case sensitively (`findAiJobRecord("j1")` and `("J1")` give different records, removing `j1` leaves `J1 j2` and
  the id-less `<job>`); after the last record is gone `<aidata>` is still there with `version="1"`,
  `note="drums & bass"` and all unknown children equal, removing that gone id returns false again, and the next add
  reuses the element (`"" after-all`); the `<job>` without an id is never removed and is still not a record.
  `null_songs_and_empty_ids_do_nothing` covers `nullptr` song for all four functions and a project with no `<aidata>`.
- [x] **`isModified()` / no file written** - `adding_and_removing_change_nothing_on_disk_or_in_the_song`:
  `QCOMPARE(song->isModified(), modifiedBefore)` after an add, a remove and a failed remove, and the already-saved
  project file is byte for byte unchanged (`QCOMPARE(readBytes(out), onDiskBefore)`) and still holds no `j9` record.
- [x] **Round trip** - `records_survive_a_save_and_a_reload`: two records added to a loaded song, saved with
  `saveProjectFile()`, the saved `<aidata>` equals the stored one (`nodesEqual(..., true)`, whitespace-tolerant), and
  after `loadProject(out)` all five records compare member-by-member with `recordsEqual()` and the whole element equals
  again; the reloaded records can be replaced and removed once more. And from the command line (fixture project = the
  Empty template with one `<aidata>` inserted before `</song>`, holding two `j`/`j9`-style records, an id-less `<job>`,
  an unknown `<stems>` child with a nested decoy `<job>`, an unknown `<params>` inside a record, a comment and a
  CDATA section):

```
$ export QT_QPA_PLATFORM=offscreen
$ <build>/lmms resave <worktree>/build/resave/fixture.mmp <worktree>/build/resave/resave1.mmp
Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
Saved <worktree>/build/resave/resave1.mmp
```

input `<aidata>`:
```
<aidata version="1" note="drums &amp; bass"><!-- a comment --><stems count="2"><stem name="drums" path="stems/drums.wav"/><job id="in-stems" kind="decoy" created="2020-01-01T00:00:00Z"/></stems><job id="j9" kind="stem-split" backend="demucs" model="htdemucs" created="2026-01-02T03:04:05Z" source="/songs/in.wav"><out file="stems/bass.wav"/><out file="stems/drums.wav"/><params tempo="120"/></job><job id="j10" kind="render" created="2026-02-28T23:59:59Z"/><job kind="no-id"/><![CDATA[raw <markup> & "quotes" here]]></aidata>
```

output `<aidata>` (attributes reordered and re-indented by LMMS's writer, as the Context section says):
```
<aidata note="drums &amp; bass" version="1">
      <!-- a comment -->
      <stems count="2">
        <stem path="stems/drums.wav" name="drums"/>
        <job kind="decoy" created="2020-01-01T00:00:00Z" id="in-stems"/>
      </stems>
      <job source="/songs/in.wav" kind="stem-split" created="2026-01-02T03:04:05Z" id="j9" backend="demucs" model="htdemucs">
        <out file="stems/bass.wav"/>
        <out file="stems/drums.wav"/>
        <params tempo="120"/>
      </job>
      <job kind="render" created="2026-02-28T23:59:59Z" id="j10"/>
      <job kind="no-id"/><![CDATA[raw <markup> & "quotes" here]]></aidata>
```

read as XML, nothing was lost (`python3 -c` over the two files, one line each):
```
fixture.mmp  | <aidata> attrs: ['note', 'version'] | direct <job> ids: ['j9', 'j10', '<no id>']
     j9 <out> files: ['stems/bass.wav', 'stems/drums.wav'] | j9 unknown child: ['params']
     unknown children of <aidata>: ['stems'] | nested <job>s (never records): ['in-stems']
resave1.mmp  | ... identical in every field above
```
Two `resave` runs in a row leave it identical (`diff` of the `<aidata>` of `resave1.mmp` and `resave2.mmp`: no
output). Untracked scratch under `<worktree>/build/` (fixtures, helper script) is not committed; `build/` is
git-ignored.
- [x] **Build warning-free, all tests pass** - the `grep -c "warning:"` and the ctest output above.

### Design notes
- Everything works on the detached deep copy `aiData()` returns; validation happens strictly before any DOM mutation
  and `setAiData()` is the last thing that runs, so a rejected record cannot leave a half-changed song.
- A replacement builds a brand-new `<job>` and `insertBefore()`s it at the position of the first stored element of
  that id, then removes every stored element of that id - which is what "keeps the position, whole element replaced,
  three become one" asks for.
- A new record is `appendChild()`ed, i.e. after the unknown children, the comment and the CDATA section.
- `<aidata>` is never deleted, not even when it ends up record-less; `removeAiJobRecord` returns false without
  calling `setAiData()` when nothing matched.
- LMMS's writer quirks (attribute reordering, re-indenting, `cleanMetaNodes()`) are accepted, not worked around.
  Nothing is printed or logged by these functions.

### PROPOSE
- `Song::aiData()` deep-copies the whole `<aidata>` on every call, so `aiJobRecords()` / `findAiJobRecord()` copy the
  entire element (including any large unknown children) just to read it. Once the CLI and GUI list records often, a
  read-only accessor that hands back a const reference to the song's own element (or a "count/iterate" entry point)
  would avoid that; it needs a `Song` change, so it is out of this package's scope.
