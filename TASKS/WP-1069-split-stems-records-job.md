---
id: WP-1069
title: "A stem split that finished leaves one job record of itself in the project"
phase: C
status: ready
depends_on: [WP-1003, WP-1004, WP-1016, WP-1026, WP-1081]
estimate_agent_hours: 0.5
human_review: none
touches: [include/StemSplitJob.h, src/core/StemSplitJob.cpp, tests/src/core/StemSplitJobTest.cpp]
---

## Context - why this exists

`lmms::ai::StemSplitJob` (`src/core/StemSplitJob.cpp`, WP-1026) submits a
`demucs`/`separate` job to the sidecar, follows it from a timer and, when the job reports
`done`, puts the stems it produced into the open song with `loadStemBundle()` +
`addStemTracks()`. Afterwards nothing says *which* job produced which stems: the project
cannot tell the user later where the stems came from, and "regenerate this clip" (plan
section 2) has nothing to regenerate from. WP-1002 gave `Song` an `<aidata>` element, and
WP-1016/WP-1081 put typed `<job>` records on top of it (`AiJobRecord`, `aiJobRecords()`,
`findAiJobRecord()`, `addAiJobRecord()`, `removeAiJobRecord()` in
`include/AiJobRecords.h`). WP-1082 wrote the first records - from the three detections.
This package is the second writer and the first one that knows a *file*: **a split that
finished records the job that ran**, and that is all it does. No reading of records, no UI,
no CLI, no removal, no new field anywhere.

Existing code - read it first, do not reimplement or change any of it:
- `src/core/StemSplitJob.cpp` / `include/StemSplitJob.h`: `start()` → `submit()` (the
  submit answer's `job_id` lands in `m_jobId`) → `poll()`, whose `"done"` branch reads
  `result.stems_file`, calls `loadStemBundle()` then `addStemTracks()`, assigns
  `m_stems = bundle->stems;` and ends with `succeedWith(added)` (which emits
  `finished(tracks)`). Every other ending - `failed`, `cancelled`, the timeout, an
  unreadable bundle, a relative `stems_file`, a job destroyed during the client's nested
  wait - goes through `failWith()` or returns without a signal.
- `include/AiJobRecords.h` / `src/core/AiJobRecords.cpp` (WP-1016 + WP-1081, both on this
  base): `struct AiJobRecord { QString id, kind, backend, modelVersion, created,
  sourceFile; QStringList outputFiles; QMap<QString, QString> results; }` and
  `bool addAiJobRecord(Song* song, const AiJobRecord& record, QString* error)` - it
  validates, creates `<aidata>` when the project has none, appends the `<job>` as the last
  one, keeps everything it does not know, replaces an existing record of the same id in
  place, **does not touch the project's modified flag and writes no file**.
  `std::vector<AiJobRecord> aiJobRecords(const Song*)` gives the direct `<job>` children in
  document order; `findAiJobRecord( *song, id )` the first one with that id exactly. In the
  file a record is one `<job id="…" kind="…" created="…" [backend="…"] [model="…"]
  [source="…">` element with one `<out file="…">` child per output file - the spelling of
  WP-1016, which this package does not touch.
- `include/StemBundle.h` / `src/core/StemBundle.cpp`: `loadStemBundle()` returns
  `StemBundle::stems` **sorted by stem name** (its own `std::sort`), and each entry's
  `filePath` is already **absolute** - `QFileInfo(path).absoluteDir()` plus
  `absoluteFilePath(fileName)`. `addStemTracks()` adds one `SampleTrack` per stem in that
  same order and returns how many it added.

What actually happens on this base (measured by running it - check for yourself, do not
take this file's word for it):
- The captured done snapshot of the real sidecar (2026-11-30 run, reproduced by the
  `doneSnapshot()` fixture in `tests/src/core/StemSplitJobTest.cpp`) has the top-level keys
  `job_id`, `backend` (`"mocksep"` there), `task`, `state`, `progress` and
  `result{artifacts, raw_dir, provenance_file, stems_file}`. **No key of a real snapshot
  names a model or a model version**, so `modelVersion` is not filled from the snapshot - it
  stays empty, and no other snapshot key is read for it.
- `QFileInfo( "./sub dir/../song.wav" ).absoluteFilePath()` is the cleaned absolute path:
  Qt 5.15 resolves `.` and `..` itself, so one `absoluteFilePath()` call is enough.
- `addAiJobRecord()` refuses only: a null song, an empty `id`, an `id` with a character
  outside `[A-Za-z0-9_.-]`, an empty `kind`, a `created` that is not exactly 20 characters
  of `YYYY-MM-DDTHH:MM:SSZ` naming a real date and an hour ≤ 23, an empty entry in
  `outputFiles`, and a `results` entry whose name is empty. Of those, only the **job id**
  can reach this code - the sidecar answers a job id, and `submitJob()` rejects an empty or
  missing one (`missing job_id in /jobs`) but not a strange one. A job id such as
  `jrec/3` is therefore refused; the split itself is fine and must stay fine. Refusing that
  record reports `job id may only contain letters, digits, '.', '-' and '_'`.
- A fresh song has no `<aidata>` at all (`song->aiData().isNull()` is true), and a job that
  ended with `failed()` leaves it that way: the saved project then holds no `<aidata>`
  element.
- Parsing back what was written needs care: `QDateTime::fromString( t, "yyyy-MM-ddTHH:mm:ssZ" )`
  reads the text as **local** time, while `QDateTime::fromString( t, Qt::ISODate )` reads the
  trailing `Z` as UTC. On a machine that is not in UTC the two differ by hours - that is how
  a record written from the local clock is caught.

## Spec - normative (this task file is the contract)

### Files (exactly these 3 source files, plus the task file; stage no others)
- `src/core/StemSplitJob.cpp` - the write: one file-local helper in the existing unnamed
  namespace, and one call to it at the one place named below.
- `include/StemSplitJob.h` - one paragraph in the class doc comment of `StemSplitJob`,
  saying which record a finished split stores, that a job ending with `failed()` stores
  nothing, that a refused record is only reported, and that nothing of it is written to
  disk before the user's next save. No existing line of that header changes.
- `tests/src/core/StemSplitJobTest.cpp` - **one new private slot**, added additively; every
  existing slot and every existing line of that file stays exactly as it is.
- No new file, no `CMakeLists.txt` line of any kind (all three files are already built), no
  other source file, no header of its own, no change to `AiJobRecords.{h,cpp}`,
  `StemBundle.{h,cpp}`, `StemImport.{h,cpp}` or `StemSplitProgressWindow.{h,cpp}`.

### The record
Build one `AiJobRecord` and store it with `addAiJobRecord(Engine::getSong(), record, &error)`
- `error` is a local `QString`. Fields, exactly:

| field | value |
| --- | --- |
| `id` | the job id this object polls: the one the **submit** answered (`m_jobId`), which every request and message of this job also names. Never the done snapshot's `job_id`, and never a newly invented id. |
| `kind` | `"stem-split"` - that exact string. |
| `backend` | the top-level `"backend"` string of the done snapshot the job was polling, taken only when that value **is a string**; empty when the key is absent or is not a string. |
| `modelVersion` | stays empty - no key of a real done snapshot names a model. Read no other snapshot key for it. |
| `created` | `QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ssZ")` - the moment the record is built, **UTC**, never the local clock (no `QDateTime::currentDateTime()` anywhere in the hunk), that exact format: 20 characters, no milliseconds, no offset. `#include <QDateTime>`. |
| `sourceFile` | `QFileInfo(m_audioFile).absoluteFilePath()` - the path the constructor got, made absolute (a relative source, or one with `.` or `..`, is recorded as the clean absolute path; `#include <QFileInfo>`). |
| `outputFiles` | the `filePath` of every stem of the bundle `loadStemBundle()` returned, in that order - which is stem **name** order, with absolute paths. Do not re-sort them (sorting those strings by path reorders them whenever a stem's name and file name disagree). |
| `results` | stays empty - a split records no answer beyond the files themselves. |

### Where it is written, and where it is not
1. In `StemSplitJob::poll()`, in the `"done"` branch, after `addStemTracks()` and the
   `m_stems = bundle->stems;` assignment and **before `succeedWith(added)`** - so a slot of
   `finished()`, e.g. the progress window, already finds the record in the song. It is not
   written inside `succeedWith()` or `failWith()`, and not before the bundle was read.
2. **Exactly one record per successful job.** Two splits whose job id is the same give one
   record - `addAiJobRecord()` replaces the older one where it stands; nothing of this
   package removes records.
3. **A job that does not get that far stores nothing at all**: `failed`, `cancelled`, the
   job timeout, a `stems_file` that cannot be read or is not absolute, a snapshot without a
   result, a bundle whose stem list is empty (that bundle is rejected with `no stems` before
   any track is added), a job destroyed during the client's wait, a submit that was refused -
   all write nothing, not even an empty `<aidata>`. The smallest bundle that does get that
   far has one stem, and its record has exactly one output file.
4. **A refused record never fails the split.** `addAiJobRecord()` returning false is
   reported with `qWarning()`, whose message names the job id and the reason the records
   gave (`error`), and nothing else differs: `finished(tracks)` is still emitted with the
   number of tracks actually added, the stem tracks are in the song, `failed()` is not
   emitted, and `job.stems()` still holds the stems. Never call `failWith()` for a record
   problem.
5. **Nothing is written to disk.** No `saveProjectFile` call, no `setAiData()` call and no
   `QDomDocument`/`QDomElement` built in `src/core/StemSplitJob.cpp`: the record goes into
   the open song only, and reaches the project file with the user's next save. WP-1016's
   contract - modified flag untouched, unknown `<aidata>` children and older records kept
   verbatim - is `addAiJobRecord()`'s business, not this package's: do not touch the
   modified flag and do not re-implement any of it.

### Tests (one new slot in the existing file, additively)
`void a_successful_split_stores_one_job_record()` - a private slot of `StemSplitJobTest`,
using that file's own existing fixtures (`FakeSidecar`, `writeWav`, `writeFile`,
`doneSnapshot`, `pumpUntil`), project data under a `QTemporaryDir`, and **job ids of its
own** (not `j7`: the existing `tracks_are_added_and_nothing_existing_changes()` slot runs
before it and now stores a record of its own). It checks, in one slot:
- at the moment `finished()` is emitted the song already holds exactly one more record than
  before the job, and the stem tracks are already in the song;
- that record's `id`, `kind`, `backend` (`"mocksep"` for the captured snapshot), empty
  `modelVersion`, empty `results`, `sourceFile` and `outputFiles` (both stem files,
  absolute, in name order) are as specified, and its `created` is 20 characters and within
  seconds of `QDateTime::currentDateTimeUtc()` when read back with `Qt::ISODate`;
- the record survives `saveProjectFile()` + `loadProject()` unchanged (`loadProject()`
  returns void, so do not wrap it in `QVERIFY`);
- a cancelled job adds no record at all, and a job id the records refuse (`jrec/3`) still
  ends with `finished(2)`, still adds its two tracks, and stores no record.

## Acceptance criteria
- [ ] A split that finished leaves exactly one new record in the open song, and it is there
      **before** `finished()` is emitted: `id` = the id the submit answered, kind
      `"stem-split"`, `backend` = the done snapshot's `"backend"`, `modelVersion` and
      `results` empty.
- [ ] `created` is the moment of the split in UTC as `yyyy-MM-ddTHH:mm:ssZ` - within seconds
      of `QDateTime::currentDateTimeUtc()` even when the machine's zone is not UTC (a record
      written from the local clock is hours off).
- [ ] `sourceFile` is absolute for a source given as a relative path or with `.`/`..` in it;
      `outputFiles` are the stems' absolute paths in **stem name** order - not path order -
      and one stem gives exactly one entry.
- [ ] `backend` is empty when the done snapshot has no `"backend"` key or has one that is not
      a string; the record is still stored.
- [ ] The record's `id` is the id the submit answered, not the done snapshot's `job_id`, even
      when the two differ.
- [ ] A job that ends with `failed()` - cancelled, failed, timed out, unreadable or relative
      `stems_file`, a bundle with no stems, job destroyed mid-wait - stores nothing, and a
      project that only ever saw such a job still has no `<aidata>` element.
- [ ] Two splits with the same job id leave one record, not two; two splits with different
      ids leave both, in document order, after whatever `<aidata>` already held (older
      records and unknown children stay where they were).
- [ ] A refused record is reported with `qWarning()` naming the job id and the reason, and
      changes nothing else: the split still ends with `finished(n)` and its tracks in the
      song; no record, no `failed()`.
- [ ] The record survives save and load: a saved project holds it with every field
      unchanged, and loading it back finds it by id. Nothing the job does writes a file.
- [ ] `include/StemSplitJob.h` gains the doc paragraph and loses no line; the job test gains
      exactly one slot and keeps all 14 of its existing ones.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including
      `StemSplitJobTest`, `AiJobRecordsTest` and `StemBundleTest`.

## Out of scope - do NOT touch
- `AiJobRecords.{h,cpp}`, `StemBundle.{h,cpp}`, `StemImport.{h,cpp}`, `Song`, `StemSplitProgressWindow.{h,cpp}`
  and every other file: no new record kinds, no new fields, no changes to validation.
- No reading records back into any window, no listing, no removal, no UI showing them, no
  CLI, no `main.cpp`, no `DataFile`, no `CMakeLists.txt` of any kind.
- No `modelVersion` (no captured snapshot names a model), no `results` entries, no
  provenance file, no `<project>.ai/` folder, no reading or writing of `audioFile`.
- No change to when the job submits, polls, times out, or which message each failure reports;
  no change to `finished()`/`failed()`/`progress()` themselves.

## Git
- Branch `wp-1069-split-stems-records-job` from commit `f1133c7ef015`. One commit:
  `WP-1069: a finished stem split stores its job record in the song`.
  Stage explicit paths only (never `git add -A`). Include
  `TASKS/WP-1069-split-stems-records-job.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Base `f1133c7ef`, branch `wp-1069-split-stems-records-job`, one commit. Everything below was run by the implementing
agent in this worktree; the build dir was `/home/shubhankar_dgx/qwen-scratch/par/WP-1069-split-stems-records-job/build/lzb.QfEcxt`
(`<worktree>/build/lzb.QfEcxt` below), reused with `--out` for every rebuild. This machine is **not** in UTC
(`/etc/timezone` = `Asia/Kolkata`, +05:30), so criterion 2 is a real check here and not a tautology.

### What was written

* `include/StemSplitJob.h` (+8/-0): one paragraph added at the end of the class doc comment of `StemSplitJob` - which
  record a finished split stores, that a `failed()` job stores nothing, that a refused record is only reported, and
  that nothing of it is written to disk before the user's next save. No existing line of the header changed
  (`git diff --numstat` says 8 additions, 0 deletions).
* `src/core/StemSplitJob.cpp` (+48/-0): `<QDateTime>`, `<QFileInfo>` and `#include "AiJobRecords.h"`; one file-local
  `recordFinishedSplit( Song*, const QString& jobId, const QJsonObject& status, const QString& audioFile, const StemBundle& )`
  in the **existing** unnamed namespace, building the `AiJobRecord` exactly as specified (`id` = `m_jobId` from the
  submit, `kind` = `"stem-split"`, `backend` only when the snapshot's `"backend"` is a string, `created` from
  `QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ssZ")`, `sourceFile` from
  `QFileInfo(m_audioFile).absoluteFilePath()`, `outputFiles` = the bundle's `filePath`s in the bundle's own order, no
  `modelVersion`, no `results`) and storing it with `addAiJobRecord(song, record, &error)`, a refused record going to
  `qWarning()`; and **one** call to it, in `poll()`'s `"done"` branch:

  ```cpp
  			const int added = addStemTracks(*bundle, Engine::getSong());
  			m_stems = bundle->stems;
  			// The record of this job goes into the open song before finished() is
  			// emitted, so a slot of that signal already finds it there. Only the song
  			// is touched: nothing here writes a file.
  			recordFinishedSplit(Engine::getSong(), m_jobId, status, m_audioFile, *bundle);
  			succeedWith(added);
  ```

  Nothing else in the file changed: `succeedWith()`, `failWith()`, the submit, the polling, the timeout and every
  failure message are byte-for-byte what they were.
* `tests/src/core/StemSplitJobTest.cpp` (+324/-0): the `QDateTime`, `QFileInfo` and `QPair` includes plus
  `AiJobRecords.h`, and exactly one new private slot `a_successful_split_stores_one_job_record()`, appended after the
  last existing slot. Its own fixtures and ids: the split source reaches the job as `./sub dir/../song.wav`; the
  two-stem bundle's stem **names** (bass, drums) and **file names** (`z_bass.wav`, `a_drums.wav`) deliberately
  disagree, so stem-name order and path order are different lists; a one-stem bundle and an empty-stem bundle; job ids
  `jrec-1` … `jrec-10`, `jrec/3` and `…-fresh`, never `j7` (the `tracks_are_added_and_nothing_existing_changes()` slot
  that runs earlier stores a `j7` record of its own, which this slot uses as part of its "older records stay where
  they were" check). The slot uses that file's existing `FakeSidecar`, `writeWav`, `writeFile`, `doneSnapshot` and
  `pumpUntil`, and one `QTemporaryDir`.

### Scope (files, criteria 10)

```
$ git status --porcelain
 M include/StemSplitJob.h
 M src/core/StemSplitJob.cpp
 M tests/src/core/StemSplitJobTest.cpp
?? TASKS/WP-1069-split-stems-records-job.md
$ git diff --numstat          # additions only - no existing line was changed or removed
8	0	include/StemSplitJob.h
48	0	src/core/StemSplitJob.cpp
324	0	tests/src/core/StemSplitJobTest.cpp
```

No other file is touched - no `CMakeLists.txt`, no `AiJobRecords.{h,cpp}`, `StemBundle.{h,cpp}`,
`StemImport.{h,cpp}`, `Song`, `StemSplitProgressWindow.{h,cpp}`, no new file, nothing in a submodule path. The three
files were already built, so `tests/CMakeLists.txt` needed no line.
```
$ grep -n "QDom\|setAiData\|saveProjectFile" src/core/StemSplitJob.cpp     # criterion 5
$ grep -n "currentDateTime()" src/core/StemSplitJob.cpp include/StemSplitJob.h   # criterion 2
```
Both print nothing: no DOM built, no `setAiData()`, no save call, and no local clock anywhere in the hunk (only
`QDateTime::currentDateTimeUtc()`).
```
$ grep -c "^	void " tests/src/core/StemSplitJobTest.cpp
22                                     # 5 FakeSidecar helpers + initTestCase + cleanupTestCase
                                       # + 14 existing slots + the 1 new one
```
The 14 existing slots are all still there (`submit_posts_the_separate_job` … `a_slot_of_progress_may_destroy_the_job`)
followed by `a_successful_split_stores_one_job_record()` at line 1364 - the class's last slot.

### Build and warnings (criterion 11)

```
$ touch include/StemSplitJob.h src/core/StemSplitJob.cpp tests/src/core/StemSplitJobTest.cpp
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out <worktree>/build/lzb.QfEcxt
/home/shubhankar_dgx/qwen-scratch/par/WP-1069-split-stems-records-job/build/lzb.QfEcxt
lz_build exit=0
$ grep -c "warning:" <worktree>/build/lzb.QfEcxt/lz_build.log
0
$ grep -c "error:"   <worktree>/build/lzb.QfEcxt/lz_build.log
0
$ grep -c "note:"    <worktree>/build/lzb.QfEcxt/lz_build.log
0
$ grep -n "StemSplitJob" <worktree>/build/lzb.QfEcxt/lz_build.log | head -4
220:[ 13%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/StemSplitJob.cpp.o
436:[ 53%] Building CXX object tests/CMakeFiles/StemSplitJobTest.dir/src/core/StemSplitJobTest.cpp.o
437:[ 53%] Linking CXX executable StemSplitJobTest
```
That is the reported run: the three sources were `touch`ed first, so one log really covers both changed translation
units (and the header change pulled in the dependents too).

```
$ tail -3 <worktree>/build/lzb.QfEcxt/lz_build.log      # ctest, run by lz_build.sh --test
100% tests passed, 0 tests failed out of 55

Total Test time (real) =  24.40 sec
$ grep -nE "Test #.*(StemSplitJobTest|AiJobRecordsTest|StemBundleTest)" <worktree>/build/lzb.QfEcxt/lz_build.log
541:12/55 Test #51: StemSplitJobTest .................   Passed   17.24 sec
567:25/55 Test  #2: AiJobRecordsTest .................   Passed    2.52 sec
618:53/55 Test #47: StemBundleTest ...................   Passed    0.02 sec
```

The three named suites were also run by hand, per slot, against the same build dir:

```
$ QT_QPA_PLATFORM=offscreen <builddir>/tests/StemSplitJobTest; echo exit=$?
exit=0
Totals: 17 passed, 0 failed, 0 skipped, 0 blacklisted, 16773ms
$ QT_QPA_PLATFORM=offscreen <builddir>/tests/AiJobRecordsTest | tail -1
********* Finished testing of AiJobRecordsTest *********      (exit 0, 17 passed, 0 failed)
$ QT_QPA_PLATFORM=offscreen <builddir>/tests/StemBundleTest | tail -1
********* Finished testing of StemBundleTest *********        (exit 0, 21 passed, 0 failed)
```

### The criteria, as the new slot measured them

All of this is one run of the new slot; the values below are from the log of that run.

1. **One record, there before `finished()`.** A `finished()` slot of the job reads the song *during the emit*: the
   record count is the count before the job **+1** and the two stem tracks are already in the song at that same
   moment (`recordsAtFinished == idsBefore.size() + 1`, `tracksAtFinished == tracksBefore + 2`), and
   `findAiJobRecord(song, "jrec-1")` holds: `id=jrec-1`, `kind=stem-split`, `backend=mocksep`, empty `modelVersion`,
   empty `results`:
   ```
   QDEBUG : StemSplitJobTest::a_successful_split_stores_one_job_record() the finished split stored id=jrec-1
            kind=stem-split backend=mocksep model=(none) created=2026-12-13T23:25:40Z
            source=/tmp/StemSplitJobTest-PPcQOp/song.wav outputs=/tmp/StemSplitJobTest-PPcQOp/z_bass.wav,
            /tmp/StemSplitJobTest-PPcQOp/a_drums.wav
   ```
2. **`created` in UTC.** `created.size() == 20`, and read back with `Qt::ISODate` it is within seconds of
   `QDateTime::currentDateTimeUtc()` - here exactly 0 s:
   ```
   QDEBUG : StemSplitJobTest::a_successful_split_stores_one_job_record() created "2026-12-13T23:25:40Z" read back
            with Qt::ISODate is 0 s off QDateTime::currentDateTimeUtc(), which is 2026-12-13T23:25:40Z right now
   ```
   The local wall clock at that instant was `2026-12-14T04:55:40` (`Asia/Kolkata`, +05:30 - the `date` run below was
   taken a few minutes earlier and shows the same offset), so a record written from `currentDateTime()` would have
   been 19800 s off and the slot's `utcDrift <= 5` check would have failed:
   ```
   $ date '+%Z %Y-%m-%dT%H:%M:%S'; date -u '+%Y-%m-%dT%H:%M:%SZ'; cat /etc/timezone
   IST 2026-12-14T04:48:29
   2026-12-13T23:18:29Z
   Asia/Kolkata
   ```
3. **`sourceFile` absolute and cleaned; `outputFiles` in stem name order.** The job got `./sub dir/../song.wav`; the
   record holds `QDir::currentPath() + "/song.wav"` (the slot's own `QTemporaryDir` is the working directory), passes
   `QFileInfo(...).isAbsolute()` and equals `QDir::cleanPath()` of itself. The two stems are named `bass`/`drums` and
   live in `z_bass.wav`/`a_drums.wav`, so the recorded list `z_bass.wav, a_drums.wav` can only be name order - sorting
   those paths would have put `a_drums.wav` first. The one-stem bundle gives a record with exactly one output file
   (`repeated->outputFiles.count() == 1`).
4. **`backend` empty when absent or not a string, record still stored.** Two snapshots - one with no `"backend"` key
   (`jrec-3`), one with `"backend": 7` (`jrec-4`) - each end `finished(2)` and each leaves a record whose `backend` is
   empty and whose other fields (`kind`, empty `modelVersion`, both stem files) are as specified.
5. **The id is the submit's, not the snapshot's.** The submit answers `jrec-1` while `doneSnapshot()` names
   `"job_id":"j7"`; the record is `jrec-1`, the status request was `GET /jobs/jrec-1`, and the count check
   (`+1` new record) rules out an implementation that stored or replaced under `j7` - the `j7` record the earlier slot
   left keeps its place in document order.
6. **Jobs that do not get that far store nothing.** Six cases - `cancelled`, `failed` (with the sidecar's message),
   the job timeout (`jobTimeout 0`, "sidecar job timed out after 0 ms"), an unreadable `stems_file`
   ("cannot read /no/such/dir/stems.json"), a relative `stems_file` ("stems_file must be an absolute path:
   stems.json") and an empty stem list ("no stems") - each end with exactly one `failed()` and its expected message,
   each leave `findAiJobRecord(*, id)` empty, the record list byte-for-byte the same `expectedIds`, and no track added.
   The same six on a project that was just saved and reloaded with no `<aidata>` at all (`song->aiData().isNull()`
   after `clearProject()` + `saveProjectFile()` + `loadProject()`) still leave `song->aiData().isNull()` - no empty
   `<aidata>` element is created - and `aiJobRecords(song).size() == 0`.
7. **One record per job id, both ids kept, order kept.** Two splits under `jrec-2` leave the record count at
   `before + 1`; the four ids this slot added, `jrec-1 … jrec-4`, stand after every id the song already held
   (`idsBefore`, which contains the earlier slot's `j7`) in the order they were written - `QCOMPARE(storedIds(),
   idsBefore + [jrec-1, jrec-2, jrec-3, jrec-4])` passes both before and after the failing jobs.
8. **A refused record is only reported.** The submit answering `jrec/3` still ends `finished(2)`, still adds its two
   tracks (`song->tracks().size() == tracksBeforeFailures + 2`), never emits `failed()`, and stores no record. The
   warning names the id and the reason `addAiJobRecord()` gave:
   ```
   QWARN  : StemSplitJobTest::a_successful_split_stores_one_job_record() could not store the job record of stem
            split jrec/3: job id may only contain letters, digits, '.', '-' and '_'
   ```
9. **Save and load keep it; the job writes no file.** Right after the first split finished, the temporary dir's file
   list is still exactly the fixture files it held before the job - no project file. Only the slot's own
   `saveProjectFile()` writes one; after `loadProject()` of that file, `findAiJobRecord(song, "jrec-1")` returns a
   record whose `id`, `kind`, `backend`, `modelVersion`, `created`, `sourceFile`, `outputFiles` and (empty) `results`
   compare equal to the stored one. `loadProject()` is not wrapped in `QVERIFY` (it returns void).

### Observation, not a change request

`loadProject()` of the project the slot saved prints
`Sample not found: userladspa:tmp/StemSplitJobTest-LVZkyY/drums.wav` (and two more) - those are the tracks the
*earlier* `tracks_are_added_and_nothing_existing_changes()` slot put in the song, whose `QTemporaryDir` was deleted
when that slot ended. It is LMMS's existing sample-path behaviour on missing files, unrelated to `<aidata>`, and none
of this slot's checks looks at those clips; the record itself reads back unchanged. Nothing outside this package's
scope needed changing, so there is no `PROPOSE:` note.

### Git

```
$ git checkout -b wp-1069-split-stems-records-job f1133c7ef015
$ git add include/StemSplitJob.h src/core/StemSplitJob.cpp tests/src/core/StemSplitJobTest.cpp \
      TASKS/WP-1069-split-stems-records-job.md
$ git commit -m "WP-1069: a finished stem split stores its job record in the song" ...
```
One commit, explicit paths, nothing pushed or merged; the working tree is clean afterwards.
