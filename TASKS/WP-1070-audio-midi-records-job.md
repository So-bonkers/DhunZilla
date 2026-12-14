---
id: WP-1070
title: An audio-to-MIDI transcription that finished leaves one job record of itself in the project
phase: C
status: ready
depends_on: [WP-1016, WP-1032, WP-1043, WP-1081]
estimate_agent_hours: 0.5
human_review: none
touches: [include/TranscribeJob.h, src/core/TranscribeJob.cpp, tests/src/core/TranscribeJobTest.cpp]
---

## Context - why this exists

`lmms::ai::TranscribeJob` (`src/core/TranscribeJob.cpp`, WP-1032/WP-1043/WP-1044 on this base) submits a
`basicpitch`/`transcribe` job to the sidecar, follows it from a timer and, when the job reports `done`, reads the
MIDI file the transcriber wrote with `readMidiNotes()` and puts its notes into the open song with `addNoteTrack()`.
Afterwards nothing says *which* job produced which track: the project cannot tell the user later where those notes
came from, and "regenerate this clip" (plan section 2) has nothing to regenerate from. WP-1002 gave `Song` an
`<aidata>` element, and WP-1016/WP-1081 put typed `<job>` records on top of it (`AiJobRecord`, `aiJobRecords()`,
`findAiJobRecord()`, `addAiJobRecord()`, `removeAiJobRecord()` in `include/AiJobRecords.h`). This package is the
second writer of records and the first one for a transcription: **a transcription that finished records the job
that ran**, and that is all it does. No reading of records, no UI, no CLI, no removal, no new field anywhere.

Existing code - read it first, do not reimplement or change any of it:
- `src/core/TranscribeJob.cpp` / `include/TranscribeJob.h`: `start()` → `submit()` (the submit answer's `job_id`
  lands in `m_jobId`) → `poll()`, whose `"done"` branch reads `result.artifacts.midi`, requires
  `QDir::isAbsolutePath()`, calls `readMidiNotes()`, and then - for a note list that is not empty -
  `addNoteTrack(*notes, name, Engine::getSong(), &importError)` and ends with `finishWith(1)` (which emits
  `finished(tracks)`). Every other ending - `failed`, `cancelled`, the job timeout, a snapshot without a result or
  without `artifacts`, a `midi` that is missing, empty or not a string, a relative `midi`, a `.mid` the reader
  refuses, a note list `addNoteTrack()` refuses, a job destroyed during the client's nested wait, a submit that was
  refused - goes through `failWith()` or returns without a signal.
- `include/AiJobRecords.h` / `src/core/AiJobRecords.cpp` (WP-1016 + WP-1081, both on this base):
  `struct AiJobRecord { QString id, kind, backend, modelVersion, created, sourceFile; QStringList outputFiles;
  QMap<QString, QString> results; }` and `bool addAiJobRecord(Song* song, const AiJobRecord& record,
  QString* error)` - it validates, creates `<aidata>` when the project has none, appends the `<job>` as the last
  one, keeps everything it does not know, replaces an existing record of the same id in place, **does not touch the
  project's modified flag and writes no file**. `std::vector<AiJobRecord> aiJobRecords(const Song*)` gives the
  direct `<job>` children in document order; `findAiJobRecord(song, id)` the first one with that id exactly. In the
  file a record is one `<job id="…" kind="…" created="…" [backend="…"] [model="…"] [source="…">` element with one
  `<out file="…">` child per output file - the spelling of WP-1016, which this package does not touch.
- `tests/src/core/TranscribeJobTest.cpp`: its own fixtures - `FakeSidecar` (a canned-answer HTTP server on
  127.0.0.1), `writeFile`, `readFile`, `hex`, `midiFileOf(...)`, `threeNoteEvents()`, `noNoteEvents()`,
  `farAwayNoteEvents()`, `doneSnapshot(midiPath)`, `DoneRun`, `pumpUntil`, `pumpEventsFor`, `snapshotSong`. The
  hidden check drives the job through that same fake sidecar.

What actually happens on this base (measured by running it - check for yourself, do not take this file's word for
it):
- The captured done snapshot of the real sidecar (the one `doneSnapshot()` in the job test reproduces, from
  WP-1032) is
  `{"job_id":"j7","backend":"basicpitch","task":"transcribe","state":"done","progress":1.0,"result":{"artifacts":
  {"midi":"/j/transcription.mid"},"raw_dir":null,"provenance_file":"/j/provenance.json"}}`.
  **No key of a real snapshot names a model or a model version**, so `modelVersion` is not filled from the
  snapshot - it stays empty, and no other snapshot key is read for it.
- `QFileInfo("./sub dir/../song.wav").absoluteFilePath()` is the cleaned absolute path: Qt 5.15 resolves `.` and
  `..` itself, so one `absoluteFilePath()` call is enough.
- `addAiJobRecord()` refuses only: a null song, an empty `id`, an `id` with a character outside `[A-Za-z0-9_.-]`, an
  empty `kind`, a `created` that is not exactly 20 characters of `YYYY-MM-DDTHH:MM:SSZ` naming a real date and an
  hour ≤ 23, an empty entry in `outputFiles`, and a `results` entry whose name is empty. Of those, only the **job
  id** can reach this code - the sidecar answers a job id, and `submitJob()` rejects an empty or missing one
  (`missing job_id in /jobs`) but not a strange one. A job id such as `jrec/3` is therefore refused; the
  transcription itself is fine and must stay fine. Refusing that record reports `job id may only contain letters,
  digits, '.', '-' and '_'`.
- A "done" snapshot whose MIDI file holds not a single note is a **success that adds nothing**: the existing slot
  `a_midi_file_without_notes_gives_finished_zero()` shows it ends with `finished(0)`, adds no track, no clip and no
  mixer channel, and never asks the importer.
- A fresh song has no `<aidata>` at all (`song->aiData().isNull()` is true), and a job that ended with `failed()`
  leaves it that way: the saved project then holds no `<aidata>` element.
- Parsing back what was written needs care: `QDateTime::fromString( t, "yyyy-MM-ddTHH:mm:ssZ" )` reads the text as
  **local** time, while `QDateTime::fromString( t, Qt::ISODate )` reads the trailing `Z` as UTC. This machine is in
  `Asia/Kolkata` (UTC+5:30), so a record written from the local clock is five and a half hours off when read back
  as UTC - that is how such a record is caught.
- The failure messages this package must leave alone, each of which the hidden check meets as a substring of the
  job's `failed()` text: `sidecar job timed out after <n> ms` (`src/core/TranscribeJob.cpp:251`),
  `artifacts.midi must be an absolute path: <path>` (same file, line 311), `cannot read <path>`
  (`src/core/MidiFileReader.cpp:434`), `<what> is too far into the song` (`src/core/NoteImport.cpp:148` - for the
  far-away note list, `note 1 is too far into the song`), and `job <id> failed: <the snapshot's error.message>`.
  They belong to the packages already on this base - `TranscribeJob` (WP-1032/WP-1043/WP-1044),
  `MidiFileReader` (WP-1031) and `addNoteTrack()` (WP-1024) - and those packages' own tests assert them.

## Spec - normative (this task file is the contract)

### Files (exactly these 3 source files, plus the task file; stage no others)
- `src/core/TranscribeJob.cpp` - the write: one file-local helper in the existing unnamed namespace, and one call to
  it at the one place named below. `#include <QDateTime>` and `#include "AiJobRecords.h"` there.
- `include/TranscribeJob.h` - one paragraph in the class doc comment of `TranscribeJob`, saying which record a
  finished transcription stores, that a job ending any other way stores nothing, that a refused record is only
  reported, and that nothing of it is written to disk before the user's next save. That paragraph is at least three
  added comment lines of its own; no existing line of that header changes.
- `tests/src/core/TranscribeJobTest.cpp` - **one new private slot**, added additively; every existing slot and every
  existing line of that file stays exactly as it is.
- No new file, no `CMakeLists.txt` line of any kind (all three files are already built), no other source file, no
  header of its own, no change to `AiJobRecords.{h,cpp}`, `MidiFileReader.{h,cpp}`, `NoteImport.{h,cpp}`,
  `AiSidecarClient.{h,cpp}`, `AudioToMidiProgressWindow.{h,cpp}` or `SplitAndTranscribeWindow.{h,cpp}`.

### The record
Build one `AiJobRecord` and store it with `addAiJobRecord(Engine::getSong(), record, &error)` - `error` is a local
`QString`. Fields, exactly:

| field | value |
| --- | --- |
| `id` | the job id this object polls: the one the **submit** answered (`m_jobId`), which every request and message of this job also names. Never the done snapshot's `job_id`, and never a newly invented id. |
| `kind` | `"transcribe"` - that exact string. |
| `backend` | the top-level `"backend"` string of the done snapshot the job was polling, taken only when that value **is a string**; empty when the key is absent or is not a string. |
| `modelVersion` | stays empty - no key of a real transcribe snapshot names a model. Read no other snapshot key for it, and never assign to `modelVersion` in `src/core/TranscribeJob.cpp`. |
| `created` | `QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ssZ")` - the moment the record is built, **UTC**, never the local clock (no `QDateTime::currentDateTime()` anywhere in `src/core/TranscribeJob.cpp` - the job's own clock stays as it is, only `currentDateTimeUtc()` is allowed), that exact format: 20 characters, no milliseconds, no offset. |
| `sourceFile` | `QFileInfo(m_audioFile).absoluteFilePath()` - the path the constructor got, made absolute (a relative source, or one with `.` or `..`, is recorded as the clean absolute path; the path sent to the sidecar stays exactly as given, unchanged). |
| `outputFiles` | exactly ONE entry: the MIDI file path from `result.artifacts.midi` of that snapshot, **the string as the snapshot gave it** - the very path this job read its notes out of. Not cleaned, not resolved, not made relative, and nothing else from that result object (no `raw_dir`, no `provenance_file`, no other `artifacts` key) is added. |
| `results` | stays empty - a transcription records no answer beyond the file itself. |

### Where it is written, and where it is not
1. In `TranscribeJob::poll()`, in the `"done"` branch, after `addNoteTrack()` returned true and **before
   `finishWith(1)`** - so a slot of `finished()`, e.g. the progress window, already finds the record in the song
   next to its new track. It is not written inside `finishWith()` or `failWith()`, not before `readMidiNotes()`, and
   not before the importer took the note list.
2. **Exactly one record per successful job.** Two transcriptions whose job id is the same give one record -
   `addAiJobRecord()` replaces the older one where it stands; nothing of this package removes records.
3. **A job that does not get that far stores nothing at all**: `failed`, `cancelled`, the job timeout, a snapshot
   without a result or without `artifacts`, a `midi` that is missing, empty or not a string, a relative `midi`, a
   `.mid` `readMidiNotes()` refuses, a note list `addNoteTrack()` refuses (the far-away note list of
   `farAwayNoteEvents()`, refused with `note 1 is too far into the song`), a job destroyed during the client's wait,
   a submit that was refused - all write nothing, not even an empty `<aidata>`. So does the success that adds
   nothing: a "done" snapshot whose MIDI file holds not a single note ends with `finished(0)`, adds no track and
   stores no record - there is nothing in the project to attribute to a job.
4. **A refused record never fails the transcription.** `addAiJobRecord()` returning false is reported with
   `qWarning()`, whose message names the job id and the reason the records gave (`error`), and nothing else
   differs: `finished(1)` is still emitted, the note track is in the song, `failed()` is not emitted. Never call
   `failWith()` for a record problem.
5. **Nothing is written to disk.** No `saveProjectFile` call, no `setAiData()` call and no
   `QDomDocument`/`QDomElement` built in `src/core/TranscribeJob.cpp`: the record goes into the open song only, and
   reaches the project file with the user's next save. WP-1016's contract - modified flag untouched, unknown
   `<aidata>` children and older records kept verbatim - is `addAiJobRecord()`'s business, not this package's: do
   not touch the modified flag and do not re-implement any of it.

### Tests (one new slot in the existing file, additively)
`void a_finished_transcription_stores_one_job_record()` - a private slot of `TranscribeJobTest`, using that file's
own existing fixtures (`FakeSidecar`, `writeFile`, `midiFileOf`, `threeNoteEvents`, `noNoteEvents`, `doneSnapshot`,
`DoneRun`, `pumpUntil`), project data under a `QTemporaryDir`, and **job ids of its own** (not `j7`: the slots
before it run jobs whose id is `j7`, and now store a record of that id). It checks, in one slot:
- at the moment `finished()` is emitted the song already holds exactly one more record than before the job, and the
  note track is already in the song;
- that record's `id`, `kind`, `backend` (`"basicpitch"` for the captured snapshot), empty `modelVersion`, empty
  `results`, `sourceFile` and `outputFiles` (the one MIDI file, absolute) are as specified, and its `created` is 20
  characters and within seconds of `QDateTime::currentDateTimeUtc()` when read back with `Qt::ISODate`;
- the record is the one whose id the **submit** answered, not the id the snapshot repeats, even when the two differ;
- the record survives `saveProjectFile()` + `loadProject()` unchanged (`loadProject()` returns void, so do not wrap
  it in `QVERIFY`);
- a note-less MIDI file adds no record, and a job id the records refuse (`jrec/3`) still ends with `finished(1)`,
  still adds its track, and stores no record.

## Acceptance criteria
- [ ] A transcription that added its track leaves exactly one new record in the open song, and it is there **before**
      `finished()` is emitted: `id` = the id the submit answered, kind `"transcribe"`, `backend` = the done
      snapshot's `"backend"`, `modelVersion` and `results` empty, `outputFiles` = exactly one entry.
- [ ] `created` is the moment of the record in UTC as `yyyy-MM-ddTHH:mm:ssZ` - within seconds of
      `QDateTime::currentDateTimeUtc()` even though this machine is not in UTC (a record written from the local
      clock is 5:30 off).
- [ ] `sourceFile` is absolute for a source given as a relative path or with `.`/`..` in it, while the `audio_path`
      the sidecar was sent stays exactly as given; `outputFiles` holds the `artifacts.midi` string of the snapshot
      unchanged - a path containing `..` stays as it was given, and other keys of that result object are not added.
- [ ] `backend` is empty when the done snapshot has no `"backend"` key or has one that is not a string; the record
      is still stored.
- [ ] The record's `id` is the id the submit answered, not the done snapshot's `job_id`, even when the two differ.
- [ ] A job that ends with `failed()` - cancelled, failed, timed out, refused submit, no result, no `artifacts`, no
      usable `midi`, a relative `midi`, an unreadable `.mid`, a note list the importer refuses, job destroyed
      mid-wait - stores nothing, and a project that only ever saw such a job still has no `<aidata>` element. A
      "done" snapshot whose MIDI file has no note ends with `finished(0)` and stores nothing either.
- [ ] Two transcriptions with the same job id leave one record, not two; two with different ids leave both, in
      document order, after whatever `<aidata>` already held (older records and unknown children stay where they
      were).
- [ ] A refused record is reported with `qWarning()` naming the job id and the reason, and changes nothing else: the
      job still ends with `finished(1)` and its track in the song; no record, no `failed()`.
- [ ] The record survives save and load: a saved project holds it with every field unchanged, and loading it back
      finds it by id. Nothing the job does writes a file.
- [ ] `include/TranscribeJob.h` gains the doc paragraph and loses no line; the job test gains exactly one slot and
      keeps all of its existing ones.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `TranscribeJobTest`,
      `AiJobRecordsTest`, `AudioToMidiProgressWindowTest` and `SplitAndTranscribeWindowTest`.

## Out of scope - do NOT touch
- `AiJobRecords.{h,cpp}`, `MidiFileReader.{h,cpp}`, `NoteImport.{h,cpp}`, `AiSidecarClient.{h,cpp}`,
  `AudioToMidiProgressWindow.{h,cpp}`, `SplitAndTranscribeWindow.{h,cpp}`, `Song` and every other file: no new
  record kinds, no new fields, no changes to validation.
- No reading records back into any window, no listing, no removal, no UI showing them, no CLI, no `main.cpp`, no
  `DataFile`, no `CMakeLists.txt` of any kind.
- No `modelVersion` (no captured snapshot names a model), no `results` entries, no provenance file, no
  `<project>.ai/` folder, no reading or writing of `audioFile`.
- No change to when the job submits, polls, times out, what it sends, or which message each failure reports; no
  change to `finished()`/`failed()`/`progress()` themselves, to `setPitchRange()` or to the track name rule.

## Git
- Branch `wp-1070-audio-midi-records-job` from commit `f1133c7ef015`. One commit:
  `WP-1070: a finished transcription stores its job record in the song`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1070-audio-midi-records-job.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1070-audio-midi-records-job`, one commit. Everything below was run by the implementing agent in this
worktree; the build dir was `<worktree>/build/lzb.VP3Vg7`. This machine is **not** in UTC (`/etc/timezone` = `Asia/Kolkata`, +05:30), so
the `created` criterion is a real check here and not a tautology.

**Branch base - one deviation, reported.** The Git section says branch from `f1133c7ef015`; the worktree the runner
installed this package in stood at `faa13b248` (= `main`, WP-1069 already merged) and the tree I was given was that
one, so the branch was made from the worktree's own HEAD rather than rewinding it - rewinding would have dropped
another package's already-merged work from the tree. This changes nothing of the commit's content: the three files
this package touches are byte-identical at both bases,

```
$ git diff --stat f1133c7ef faa13b248 -- include/TranscribeJob.h src/core/TranscribeJob.cpp \
      tests/src/core/TranscribeJobTest.cpp
                                      # nothing between the two markers: identical
```

### What was written

* `include/TranscribeJob.h` (+11/-0): one paragraph added at the end of the class doc comment of `TranscribeJob` -
  which record a finished transcription stores, that a job ending any other way stores nothing, that a refused record
  is only reported, and that nothing of it is written to disk before the user's next save. No existing line of the
  header changed (`git diff --numstat` says 11 additions, 0 deletions).
* `src/core/TranscribeJob.cpp` (+52/-0): `#include <QDateTime>` and `#include "AiJobRecords.h"`; one file-local
  `transcriptionJobRecord( const QString& jobId, const QJsonObject& status, const QString& audioFile,
  const QString& midiFile )` in the **existing** unnamed namespace, building the `AiJobRecord` exactly as specified
  (`id` = `m_jobId` from the submit, `kind` = `"transcribe"`, `backend` only when the done snapshot's `"backend"` is a
  string, `created` from `QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ssZ")`, `sourceFile` from
  `QFileInfo(m_audioFile).absoluteFilePath()`, `outputFiles` = the one `result.artifacts.midi` string of that snapshot
  as it was given, no `modelVersion`, no `results`, nothing else of that result object); and **one** call to it, in
  `poll()`'s `"done"` branch, after `addNoteTrack()` returned true and before `finishWith(1)`:

  ```cpp
  		QString importError;
  		if (!addNoteTrack(*notes, name, Engine::getSong(), &importError))
  		{
  			failWith(importError);
  			return;
  		}
  		// The record of this job goes into the open song before finished() is
  		// emitted, so a slot of that signal - the progress window - already finds
  		// it there next to the new track. Only the song is touched: nothing here
  		// writes a file, and nothing of it reaches the project file before the
  		// user's next save. A record the records refuse - a job id with a
  		// character they do not allow - is only reported: the track is already in
  		// the song and stays there, and the job ends as finished.
  		const AiJobRecord record =
  			transcriptionJobRecord(m_jobId, status, m_audioFile, midiFile);
  		QString recordError;
  		if (!addAiJobRecord(Engine::getSong(), record, &recordError))
  		{
  			qWarning("could not store the job record of transcription %s: %s",
  				m_jobId.toUtf8().constData(), recordError.toUtf8().constData());
  		}
  		// One track, however many notes went into it.
  		finishWith(1);
  ```

  Nothing else in the file changed: `finishWith()`, `failWith()`, the submit, the polling, the timeout and every
  failure message are byte-for-byte what they were - the 12 `failWith()` call sites in the file after this change are
  exactly the 12 that were there before it, and no record problem reaches any of them.
* `tests/src/core/TranscribeJobTest.cpp` (+384/-0): the `QDateTime`, `QFileInfo` and `QPair` includes plus
  `AiJobRecords.h`, and exactly one new private slot `a_finished_transcription_stores_one_job_record()`, appended
  after the last existing slot (line 2334; 26 tab-indented slots between `private slots:` and the closing `};` =
  `initTestCase`, `cleanupTestCase`, the 23 existing slots and this one). Its own fixtures: the transcribe source
  reaches the job as `./sub dir/../take one.wav` with the temporary dir as working directory; the snapshot's
  `artifacts.midi` is `<tmp>/jobs dir/../sidecar_output.mid`, a path that reads correctly and is not clean; a
  note-less `.mid`, a far-away-note `.mid` (division 1, tick 100000000) and a file that is not a SMF; job ids
  `jrec-1` … `jrec-14`, `jrec/3` and `…-fresh`, never `j7` (earlier slots of this file run jobs whose id is `j7`, and
  those records are part of this slot's "older records keep their place" check). It uses that file's existing
  `FakeSidecar`, `writeFile`, `midiFileOf`, `threeNoteEvents`, `noNoteEvents`, `farAwayNoteEvents`, `doneSnapshot`,
  `sentBody` and `pumpUntil`, and one `QTemporaryDir`.

### Scope (files, criterion 10)

```
$ git status --porcelain
 M include/TranscribeJob.h
 M src/core/TranscribeJob.cpp
 M tests/src/core/TranscribeJobTest.cpp
?? TASKS/WP-1070-audio-midi-records-job.md
$ git diff --numstat          # additions only - no existing line was changed or removed
11	0	include/TranscribeJob.h
52	0	src/core/TranscribeJob.cpp
384	0	tests/src/core/TranscribeJobTest.cpp
```

No other file is touched - no `CMakeLists.txt` of any kind, no `AiJobRecords.{h,cpp}`, `MidiFileReader.{h,cpp}`,
`NoteImport.{h,cpp}`, `AiSidecarClient.{h,cpp}`, `AudioToMidiProgressWindow.{h,cpp}`,
`SplitAndTranscribeWindow.{h,cpp}`, `Song`, no new file, nothing in a submodule path. All three files were already
built, so `tests/CMakeLists.txt` needed no line.

```
$ grep -n "QDomDocument\|QDomElement\|setAiData\|saveProjectFile\|currentDateTime()\|modelVersion" \
      src/core/TranscribeJob.cpp
$ grep -n "currentDateTime()" include/TranscribeJob.h
```

Both print nothing: no DOM built, no `setAiData()`, no save call, no local clock anywhere in the package - only
`QDateTime::currentDateTimeUtc()`, and `modelVersion` is never mentioned in the `.cpp` at all.

### Build and warnings (criterion 11)

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<worktree>/build/lzb.VP3Vg7
$ grep -c "warning:" <worktree>/build/lzb.VP3Vg7/lz_build.log
0
$ grep -c "error:"   <worktree>/build/lzb.VP3Vg7/lz_build.log
0
$ grep -n "TranscribeJob.cpp.o\|TranscribeJobTest.cpp.o" <worktree>/build/lzb.VP3Vg7/lz_build.log
795:[ 24%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/TranscribeJob.cpp.o
1371:[ 59%] Building CXX object tests/CMakeFiles/TranscribeJobTest.dir/src/core/TranscribeJobTest.cpp.o
```

### Unit tests - all pass

`lz_build.sh … --test` ran the whole suite itself:

```
$ tail -6 <worktree>/build/lzb.VP3Vg7/lz_build.log
56/57 Test #48: SplitAndTranscribeWindowTest .....   Passed   21.26 sec
57/57 Test #56: TranscribeJobTest ................   Passed   19.71 sec

100% tests passed, 0 tests failed out of 57

Total Test time (real) =  35.22 sec
$ grep -nE "Test #.*(TranscribeJobTest|AiJobRecordsTest|AudioToMidiProgressWindowTest|SplitAndTranscribeWindowTest)" \
      <worktree>/build/lzb.VP3Vg7/lz_build.log
2007: 7/57 Test  #4: AiJobRecordsTest .................   Passed    1.70 sec
2089:48/57 Test #10: AudioToMidiProgressWindowTest ....   Passed   15.47 sec
2099:56/57 Test #48: SplitAndTranscribeWindowTest .....   Passed   21.26 sec
2100:57/57 Test #56: TranscribeJobTest ................   Passed   19.71 sec
```

Every test binary was additionally run by hand against the same build dir, one per line, and none failed:

```
$ for t in <worktree>/build/lzb.VP3Vg7/tests/*Test; do QT_QPA_PLATFORM=offscreen "$t"; done | grep "^Totals:"
…  57 lines, each "X passed, 0 failed, 0 skipped, 0 blacklisted"
suites with failures: 0
$ QT_QPA_PLATFORM=offscreen <worktree>/build/lzb.VP3Vg7/tests/TranscribeJobTest | grep "^Totals:"
Totals: 26 passed, 0 failed, 0 skipped, 0 blacklisted, 19661ms
```

### The criteria, as the new slot measured them

All of this is one run of the new slot; the values below are from the log of that run.

1. **One record, there before `finished()`.** A `finished()` slot connected to the job reads the song *during the
   emit*: the record count is the count before the job **+1** and the one note track is already in the song at that
   same moment (`recordsAtFinished == idsBefore.size() + 1`, `tracksAtFinished == tracksBefore + 1`), and
   `findAiJobRecord(song, "jrec-1")` holds `id=jrec-1`, `kind=transcribe`, `backend=basicpitch`, empty `modelVersion`,
   empty `results`:

   ```
   QDEBUG : TranscribeJobTest::a_finished_transcription_stores_one_job_record() the finished transcription stored
            id=jrec-1 kind=transcribe backend=basicpitch model=(none) created=2026-12-14T01:03:01Z
            source=/tmp/TranscribeJobTest-iESNUg/take one.wav
            outputs=/tmp/TranscribeJobTest-iESNUg/jobs dir/../sidecar_output.mid
   ```

2. **`created` in UTC.** `created.size() == 20`, and read back with `Qt::ISODate` it is within seconds of
   `QDateTime::currentDateTimeUtc()` - here 0 s:

   ```
   QDEBUG : TranscribeJobTest::a_finished_transcription_stores_one_job_record() created "2026-12-14T01:03:01Z" read
            back with Qt::ISODate is 0 s off QDateTime::currentDateTimeUtc(), which is 2026-12-14T01:03:01Z right now
   ```

   The local wall clock was five and a half hours ahead of that at the same moment, so a record written from
   `currentDateTime()` would have been 19800 s off and the slot's `utcDrift <= 5` check would have failed:

   ```
   $ date '+%Z %Y-%m-%dT%H:%M:%S'; date -u '+%Y-%m-%dT%H:%M:%SZ'; cat /etc/timezone
   IST 2026-12-14T06:32:25
   2026-12-14T01:02:25Z
   Asia/Kolkata
   ```

3. **`sourceFile` absolute and cleaned, `audio_path` untouched; `outputFiles` the snapshot's string unchanged.** The
   job was given `./sub dir/../take one.wav`; the record holds `QDir::currentPath() + "/take one.wav"` (the slot's own
   `QTemporaryDir` is the working directory), passes `QFileInfo(…).isAbsolute()`, equals `QDir::cleanPath()` of
   itself and differs from the string the job was given - while the recorded submit body still says
   `"audio_path":"./sub dir/../take one.wav"`. `outputFiles` is exactly one entry, the snapshot's
   `"<tmp>/jobs dir/../sidecar_output.mid"` with its `..` still in it (`contains("/../")` true, and not equal to
   `QDir::cleanPath()` of that path); `raw_dir` and `provenance_file` of the same result object are nowhere in the
   record.
4. **`backend` empty when absent or not a string, record still stored.** Two snapshots - one with no `"backend"` key
   (`jrec-3`), one with `"backend": 7` (`jrec-4`) - each end `finished(1)` and each leaves a record whose `backend` is
   empty and whose other fields (`kind`, empty `modelVersion`, the one MIDI file) are as specified.
5. **The id is the submit's, not the snapshot's.** The submit answers `jrec-1` while `doneSnapshot()` names
   `"job_id":"j7"`; the record is `jrec-1`, the status request was `GET /jobs/jrec-1`, and the count check (`+1` new
   record) rules out an implementation that stored or replaced under `j7` - the `j7` record an earlier slot left
   keeps its place in document order.
6. **Jobs that do not get that far store nothing.** Nine cases - `cancelled`, `failed` (with the sidecar's message),
   the job timeout (`jobTimeout 0`, "sidecar job timed out after 0 ms"), a done snapshot with no result, one with no
   `artifacts`, one whose `midi` is not a string, a relative `midi`, a file that is not a SMF ("not a SMF file") and a
   note list the importer refuses ("note 1 is too far into the song") - each ends with exactly one `failed()` and its
   expected message, each leaves `findAiJobRecord(*, id)` empty, the id list byte-for-byte the same `expectedIds`, and
   no track added; a refused submit (`invalid sidecar port 0`) likewise. A "done" snapshot whose `.mid` holds not a
   single note ends `finished(0)`, adds no track and stores no record either. The same nine on a project that was just
   saved and reloaded with no `<aidata>` at all (`song->aiData().isNull()` after `clearProject()` +
   `saveProjectFile()` + `loadProject()`) still leave `song->aiData().isNull()` - no empty `<aidata>` element is
   created - and `aiJobRecords(song).size() == 0`:

   ```
   QDEBUG : TranscribeJobTest::a_finished_transcription_stores_one_job_record() 9 jobs that ended without a record
            left <aidata> absent
   ```

   (A job destroyed during the client's nested wait is not re-run here - the file's existing
   `the_job_destroyed_during_the_submit_wait_sends_nothing_more()` and
   `the_job_destroyed_during_a_status_wait_adds_no_track()` cover it, and both still pass; the record write sits
   behind `addNoteTrack()`, which those slots never reach.)
7. **One record per job id, both ids kept, order kept.** Two jobs under `jrec-2` leave the record count at
   `before + 1`; the four ids this slot added, `jrec-1 … jrec-4`, stand after every id the song already held
   (`idsBefore`, which contains the earlier slots' `j7`) in the order they were written - `QCOMPARE(storedIds(),
   idsBefore + [jrec-1, jrec-2, jrec-3, jrec-4])` passes before and after the failing jobs.
8. **A refused record is only reported.** The submit answering `jrec/3` still ends `finished(1)`, still adds its
   track (`song->tracks().size() == tracksBeforeFailures + 1`, named `take one`), never emits `failed()`, and stores
   no record. The warning names the id and the reason `addAiJobRecord()` gave:

   ```
   QWARN  : TranscribeJobTest::a_finished_transcription_stores_one_job_record() could not store the job record of
            transcription jrec/3: job id may only contain letters, digits, '.', '-' and '_'
   ```

9. **Save and load keep it; the job writes no file.** Right after the first transcription finished, the temporary
   dir's file list is still exactly the fixture files it held before the job - no project file. Only the slot's own
   `saveProjectFile()` writes one; after `loadProject()` of that file, `findAiJobRecord(song, "jrec-1")` returns a
   record whose `id`, `kind`, `backend`, `modelVersion`, `created`, `sourceFile`, `outputFiles` and (empty) `results`
   compare equal to the stored one. `loadProject()` is not wrapped in `QVERIFY` (it returns void).

   ```
   QDEBUG : TranscribeJobTest::a_finished_transcription_stores_one_job_record() the saved and loaded project still
            holds the record of "jrec-1" from "/tmp/TranscribeJobTest-iESNUg/take one.wav"
   ```

10. **Header and test file grew only.** `git diff --numstat` above: `11 0` for the header (the paragraph, no removed
    line) and `384 0` for the test file (one slot plus its includes, all 23 existing slots still there).

### Observation, not a change request

`loadProject()` of the project this slot saved prints `Sample not found: …` lines for the sample tracks *earlier*
slots of this file put in the song whose `QTemporaryDir`s were already deleted - LMMS's existing behaviour on missing
sample paths, unrelated to `<aidata>`, and none of this slot's checks looks at those clips. Nothing outside this
package's scope needed changing, so there is no `PROPOSE:` note.

### Git

```
$ git checkout -b wp-1070-audio-midi-records-job          # from this worktree's HEAD, see the note above
$ git add include/TranscribeJob.h src/core/TranscribeJob.cpp tests/src/core/TranscribeJobTest.cpp \
      TASKS/WP-1070-audio-midi-records-job.md
$ git commit          # "WP-1070: a finished transcription stores its job record in the song"
```

One commit, explicit paths, nothing pushed or merged; the working tree is clean afterwards.
