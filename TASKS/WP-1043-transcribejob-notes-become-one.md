---
id: WP-1043
title: TranscribeJob - the notes of the transcription become one note track in the song
phase: B
status: ready
depends_on: [WP-1005, WP-1024, WP-1031, WP-1032]
estimate_agent_hours: 1
human_review: none
touches: [include/TranscribeJob.h, src/core/TranscribeJob.cpp, tests/src/core/TranscribeJobTest.cpp]
---

## Context - why this exists
`TranscribeJob` (WP-1032, on `main`) submits the sidecar's `basicpitch`/`transcribe` job, follows it from a timer and,
on `done`, reads the MIDI file the transcriber wrote and reports how many notes it has. That answer is not something
the caller can use: phase B of the plan (`dz/docs/PLAN.md`) ends at "drop a song in -> split -> transcribe the bass ->
play it on a synth", and the notes have to be **in the song**. This package does exactly that. It is package 2 of the
split of the old WP-1032; the follow-the-job half is already merged and stays as it is. The sibling to copy the shape
from is `StemSplitJob` (WP-1011/WP-1026): it puts what the sidecar produced into `Engine::getSong()` and its
`finished(int tracks)` counts the tracks it added. Afterwards `finished()` means the same thing in both jobs.

Existing code this package reuses (read it first, do not reimplement any of it):
- `include/NoteImport.h` + `src/core/NoteImport.cpp` (WP-1024) - `addNoteTrack(notes, name, song, &error)` already
  makes one mixer channel + one instrument track (TripleOscillator) + exactly one MIDI clip at position 0 out of a
  `std::vector<MidiFileNote>`, converts seconds to whole ticks at the tempo `song` has at that moment, refuses a list
  it cannot take **without adding anything**, and reports its own message. Do not duplicate any of that; call it.
- `include/StemSplitJob.h` + `src/core/StemSplitJob.cpp` - `done` branch: read what the sidecar wrote, hand it to the
  importer of the open song, `succeedWith(<tracks added>)`. Same shape here.
- `src/core/TranscribeJob.cpp` as it is now - the submit, the polling, the deadline and every `failed()` message stay
  exactly as they are; only the `done` branch and what `finished()` carries change.
- `tests/src/core/NoteImportTest.cpp` - how a test looks at the song (tracks, mixer channel names, clip notes as
  plain ticks) and the `LMMS_PLUGIN_DIR` line explained under Pitfalls.

Measured on this base (`68da5a5c5a36`), so you do not have to guess:
- `DefaultTicksPerBar` in this fork is **192** (`include/TimePos.h`), and `addNoteTrack()` uses
  `192 * bpm / 240` ticks per second: at 144 BPM that is **115.2 ticks per second**, at 90 BPM 72.
- `QFileInfo(path).baseName()` (Qt 5.15.13) cuts at the **first** dot: `take.02.wav` -> `take`,
  `/j/take 03.wav` -> `take 03`, `noext` -> `noext`, and it is **empty** for an empty path, for a path whose last
  component ends with `/` (`/j/sub dir/` -> empty), for a file name starting with a dot (`.hidden.wav` -> empty), and
  for `.` and `..`.
- A `.mid` with division `1` and one note at tick `100000000` is still accepted by `readMidiNotes()` (its own tick
  limit is `100000000`) - 50000000 seconds - and is then refused by `addNoteTrack()` with exactly
  `note 1 is too far into the song`. That is the way to reach the importer's message through the job.
- A test that looks at the added track's **instrument** must set `LMMS_PLUGIN_DIR` to
  `<build>/plugins` the way `tests/src/core/NoteImportTest.cpp` does; without it the plugins next to the test binary
  are not found and the track silently gets a `DummyInstrument` instead of the `tripleoscillator` plugin.

## Spec - normative (this task file is the contract)

### Files (these 3 source files, plus the task file; stage no others)
(The hidden check's scope rule allows exactly these 3 paths and `TASKS/WP-1043-*.md` - the task file with the handoff
filled is expected in the commit. Nothing else changes: `src/core/CMakeLists.txt` and `tests/CMakeLists.txt` already
carry both lines from WP-1032 and must stay byte-identical.)
- `include/TranscribeJob.h` - the `done` behaviour in the class documentation, and the `finished` signal's parameter.
- `src/core/TranscribeJob.cpp` - the `done` branch.
- `tests/src/core/TranscribeJobTest.cpp` - the WP-1032 test, updated: its `done`-branch slot says what a `done`
  snapshot does now (it used to prove that nothing was added), and the new cases below are added.

### Interface (exact)
Only these two things change; everything else in the class - constructor, `setPollInterval`/`pollInterval`,
`setJobTimeout`/`jobTimeout`, `start`, `running`, `progress`, `failed` - keeps the WP-1032 signature exactly:
```cpp
signals:
	void progress(int percent);
	//! The transcription arrived: the number of tracks added to the song.
	void finished(int tracks);
```
The private part is yours (WP-1032 used `finishWith(int)`; the parameter is now a track count). The class
documentation must describe what it now does: the notes go through `addNoteTrack()` into `Engine::getSong()`,
`finished()` reports the number of tracks added, the new track is named after `audioFile` and not after the sidecar's
MIDI file, an `audioFile` without a usable name gets the name `transcription`, and adding needs an initialized engine.

### Behaviour (normative)
Everything WP-1032 specified still holds, unchanged: the submit body, one request at a time, the deadline and its
message, the `state` string deciding in the same order with the same messages, `no result for job <job id>`,
`no MIDI file for job <job id>`, `artifacts.midi must be an absolute path: <path>`, the reader's message unchanged,
the progress percent, one terminal signal per job, `running()` false when the signal is delivered, and no request
after it. What changes is the end of the `done` branch - in THIS order:

1. `readMidiNotes(<absolute midi path>, &readError)` as before; if it returns nothing, `failed(<readError>)`
   unchanged (rule unchanged).
2. **No note at all**: `finished(0)`. `addNoteTrack()` is not called for an empty list at all - it would refuse it
   with a message of its own - and nothing appears in the song: no mixer channel, no track, no clip. Zero notes is a
   stated outcome, not a failure: `failed()` is not emitted.
3. **One note or more**: exactly **one** call
   `addNoteTrack(notes, name, Engine::getSong(), &importError)` - the whole `notes` vector in that one call, never one
   call per note, per MIDI channel or per clip, and never into a song of your own. `notes` is passed as
   `readMidiNotes()` returned it: not sorted, filtered, merged, deduplicated or clamped by you.
4. `name` is `QFileInfo(m_audioFile).baseName()` - the name of the audio file the constructor was given, **never** the
   name of the MIDI file the sidecar wrote - and when that base name is empty the name is the literal
   `transcription`. Both names, the track's and its mixer channel's, are that string; `addNoteTrack()` refuses an
   empty name, which is why the fallback exists. See the measured `baseName()` facts above.
5. If `addNoteTrack()` returns false, the job is over with `failed(<importError>)` - the importer's message
   **unchanged**, not prefixed, not reworded, e.g. `note 1 is too far into the song`. Nothing is in the song:
   `addNoteTrack()` adds nothing when it refuses, and you must not add anything either - no channel, no track, no clip.
6. If it returns true, the job is over with `finished(1)`: one track - the number of **tracks** added, never a note
   count, so a 5-note transcription is still `finished(1)`. What is in the song is what `addNoteTrack()` makes:
   exactly one new mixer channel named `name` at the end of the channel list, one new instrument track named `name`
   appended **after** every track that was already there, holding exactly one MIDI clip at position 0 with all the
   notes. The notes of every MIDI channel of the file are in that one clip - `MidiFileNote::channel` is ignored, as
   `addNoteTrack()` documents.
7. The tempo of the song is never changed by this package - no `setTempo` anywhere - and the seconds of the notes
   become whole ticks at the tempo the song has at that moment: 192 ticks per bar, `192 * bpm / 240` ticks per
   second. Measured with the 3-note fixture of the existing test (MIDI division 480, notes at ticks 0, 144 and 360,
   each 96 ticks long, i.e. starting at 0 s, 0.15 s and 0.375 s and each 0.1 s long; keys 60, 64 and 71; MIDI velocity
   90 of 127, which `addNoteTrack()` turns into volume 71) at 144 BPM: `(0,12,60,71)`, `(17,12,64,71)`, `(43,12,71,71)` as
   `(position, length, key, volume)`; at 90 BPM the same file gives `(0,7,60,71)`, `(11,7,64,71)`, `(27,7,71,71)`.
   A note shorter than one tick still gets one tick - that is `addNoteTrack()`'s rule, not yours.
8. Everything already in the song stays exactly as it was, in **every** branch: the tracks that were there keep their
   identity, their order, their names and their clip counts, the mixer channels that were there keep their names and
   their settings, and the only channel count change is the one new channel of a successful import. A branch that
   ends in `failed()` changes nothing at all - not a track, not a channel, not the tempo.
9. `finished()` carries the number of tracks for **every** way a job can succeed: `finished(1)` after a successful
   import, `finished(0)` for a file without notes. Nothing else ever succeeds: a `done` snapshot that is refused
   (no `result`, no usable `midi`, a relative `midi`) and every non-`done` terminal state still end in `failed()`
   with the WP-1032 message and add nothing to the song.
10. One terminal signal per job, as in WP-1032 - including a `start()` called from inside the `finished()` slot or
    after the job ended: no further request, no second signal, and **no second track**.
11. Checked in the source (the check reads these files with their comments removed, so a comment saying why
    something is not called is fine, the code may not name it): the implementation now **must** contain
    `addNoteTrack(`, `Engine::getSong`, `QFileInfo` and `NoteImport` (the `#include "NoteImport.h"` line), and it must
    still contain WP-1032's `submitJob(`, `jobStatus(`, `readMidiNotes(` and `QDir::isAbsolutePath`; `addNoteTrack(`
    appears **exactly once** in it - one call for the whole list. It may not contain `setTempo`, `jobResult(`, `launchSidecar(`, `QProcess`,
    `setPitchRange`, `min_hz`, `max_hz`, `QWidget`, `QApplication`, `QMessageBox` or `MainWindow.h`, and NEITHER file
    may contain `setPitchRange`, `min_hz`, `max_hz`, `QWidget`, `QApplication`, `QMessageBox` or `MainWindow.h`.
    Neither new-style file mentions `QThread`, `sleep`, `msleep` or `waitFor` anywhere, comments included. The
    header keeps `LMMS_TRANSCRIBE_JOB_H` and `Q_OBJECT` and the two nested namespaces `namespace lmms {` /
    `namespace ai {`.

### Acceptance criteria
- [ ] `tests/src/core/TranscribeJobTest.cpp` keeps these three slots working (exact names, WP-1032):
      `submit_posts_the_transcribe_job`, `progress_percent_from_the_snapshot`,
      `failed_job_reports_the_sidecar_message`.
- [ ] It has a slot named `the_done_snapshot_adds_one_note_track`: a real `done` snapshot over the 3-note `.mid`
      fixture -> `finished(1)`, exactly one new instrument track appended after a track that was already there, named
      after the audio file and not after the `.mid`, one mixer channel of its own with the same name, one clip at
      position 0 holding the three notes as the ticks of rule 7 at a song tempo of its own (144), and the song's
      tempo, the existing track and the existing channels unchanged. Paste it.
- [ ] Your test also shows: a `.mid` without a single note -> `finished(0)`, no `failed()`, no new track and no new
      channel; a `.mid` the importer refuses -> `failed()` with exactly `note 1 is too far into the song` and nothing
      added; the track name for `take 03.wav`, `take.02.wav`, `.hidden.wav`, a path ending in `/` and an empty audio
      path (rule 4 - the last three give `transcription`); the same `.mid` at a second song tempo landing on the
      ticks of rule 7; notes from three different MIDI channels ending up in one clip of one track; a second job
      adding a second track; and a `start()` after `finished()` adding no second track. Paste them.
- [ ] The test keeps the WP-1032 harness: a `QTcpServer` on 127.0.0.1 as the fake sidecar and a `QTemporaryDir` for the
      hand-written `.mid` fixtures - the check looks for both in the test file.
- [ ] `QT_QPA_PLATFORM=offscreen $B/tests/TranscribeJobTest` passes every slot (paste the output).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- The submit, the polling, the deadline, the terminal-state messages, the progress percent and the absolute-path rule
  are WP-1032's and stay as they are: this package only changes the end of the `done` branch and what `finished()`
  carries.
- No pitch range: no `setPitchRange`, no `min_hz` / `max_hz`, no `opts` key in the submit body. A later package adds
  it. No crash guard for a job destroyed while a request is open (`QPointer` checks) either - that is another package.
- No GUI: no widget, no dialog, no job panel, no right-click action, no `MainWindow`, no `src/gui/` file. The
  caller owns the sidecar and the port; `launchSidecar` is not called and no `QProcess` appears.
- Do not change `addNoteTrack()`, `readMidiNotes()`, `AiSidecarClient`, `StemSplitJob`, `Song`, `Track`,
  `TrackContainer`, `Mixer` or any CMake file: this package needs no new file and no new line anywhere.
- No tempo change, no time-signature change, no quantizing, no transposing, no note filtering: the note list goes to
  `addNoteTrack()` as `readMidiNotes()` returned it. No instrument choice either - the track keeps the instrument
  `addNoteTrack()` gives it.

## Git
- Branch `wp-1043-transcribejob-notes-become-one` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1043: TranscribeJob - the notes of a transcription become one note track in the song`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1043-transcribejob-notes-become-one.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1043-transcribejob-notes-become-one` from the integration base `ab2d3b041`. Three source files and this
task file; nothing else. No push, no merge.

### What changed

- `include/TranscribeJob.h` - class documentation now says what the `done` snapshot does (the notes go through
  `addNoteTrack()` into `Engine::getSong()`, `finished()` reports the number of tracks added, the track is named after
  `audioFile` and never after the sidecar's `.mid`, an `audioFile` without a usable name gets `transcription`, adding
  needs an initialized engine, the tempo is never touched), and the signal is `void finished(int tracks);`.
  `finishWith(int tracks)`. Everything else - constructor, `setPollInterval`/`pollInterval`, `setJobTimeout`/
  `jobTimeout`, `start`, `running`, `progress`, `failed`, the members - is byte-identical to WP-1032.
- `src/core/TranscribeJob.cpp` - only the end of the `done` branch: after `readMidiNotes()`, an empty note list ends
  with `finishWith(0)` without asking the importer; otherwise `QFileInfo(m_audioFile).baseName()` (or the literal
  `transcription` when it is empty) and exactly one `addNoteTrack(*notes, name, Engine::getSong(), &importError)`;
  false -> `failWith(importError)` with the importer's message unchanged, true -> `finishWith(1)`. New includes
  `QFileInfo`, `Engine.h`, `NoteImport.h`, `Song.h`. The submit, the polling, the deadline, every terminal message,
  the progress percent and the absolute-path rule are untouched.
- `tests/src/core/TranscribeJobTest.cpp` - the WP-1032 harness kept as it was (the `QTcpServer` fake sidecar, the
  `QTemporaryDir` `.mid` fixtures, `pumpUntil`), the three WP-1032 slots untouched, `the_done_snapshot_reports_the_notes_and_adds_nothing`
  replaced by `the_done_snapshot_adds_one_note_track`, and six new slots for the new cases. `initTestCase()` now sets
  `LMMS_PLUGIN_DIR` to `<build>/plugins` the way `NoteImportTest.cpp` does, so the added track really gets the
  `tripleoscillator` plugin and not a `DummyInstrument`.

### Source-level rules of criterion 11

Checked in the committed files, comments removed does not matter - these are code:

```
$ grep -c 'addNoteTrack(' src/core/TranscribeJob.cpp
1
$ grep -n -E 'addNoteTrack\(|Engine::getSong|QFileInfo|NoteImport|submitJob\(|jobStatus\(|readMidiNotes\(|QDir::isAbsolutePath' src/core/TranscribeJob.cpp
31:#include <QFileInfo>
38:#include "NoteImport.h"
137:	if (!submitJob(m_port, "basicpitch", "transcribe", params, &jobId, &error))
165:	if (!jobStatus(m_port, m_jobId, &status, &error))
201:		if (!QDir::isAbsolutePath(midiFile))
209:		const auto notes = readMidiNotes(midiFile, &readError);
230:		QString name = QFileInfo(m_audioFile).baseName();
240:		if (!addNoteTrack(*notes, name, Engine::getSong(), &importError))
$ grep -n -i -E 'setPitchRange|min_hz|max_hz|QWidget|QApplication|QMessageBox|MainWindow|QThread|sleep|msleep|waitFor|setTempo|jobResult\(|launchSidecar\(|QProcess' include/TranscribeJob.h src/core/TranscribeJob.cpp
$ # that grep printed nothing at all: none of those strings occurs in either file, comments included
```

The header still has `LMMS_TRANSCRIBE_JOB_H`, `Q_OBJECT`, `namespace lmms {` and `namespace ai {`.

### Build, warning-free, and every unit test

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/wp1043" | tail -1)
$ echo "$B"
<worktree>/build/wp1043
$ grep -c -i "warning:" "$B/lz_build.log"; grep -c -i "error:" "$B/lz_build.log"
0
0
$ grep "tests passed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 38
```

The ctest lines for the tests this package touches:

```
36/38 Test #37: TranscribeJobTest ................   Passed   12.59 sec
37/38 Test #3: AiSidecarClientTest ................   Passed   16.00 sec
38/38 Test #34: StemSplitJobTest .................   Passed   17.33 sec
```

### `QT_QPA_PLATFORM=offscreen $B/tests/TranscribeJobTest` - every slot

```
********* Start testing of TranscribeJobTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : TranscribeJobTest::initTestCase()
PASS   : TranscribeJobTest::submit_posts_the_transcribe_job()
PASS   : TranscribeJobTest::progress_percent_from_the_snapshot()
PASS   : TranscribeJobTest::failed_job_reports_the_sidecar_message()
PASS   : TranscribeJobTest::the_done_snapshot_adds_one_note_track()
PASS   : TranscribeJobTest::the_same_midi_at_a_second_song_tempo()
PASS   : TranscribeJobTest::notes_of_three_midi_channels_become_one_clip()
PASS   : TranscribeJobTest::a_second_job_adds_a_second_track()
PASS   : TranscribeJobTest::the_track_name_comes_from_the_audio_file()
PASS   : TranscribeJobTest::a_midi_file_the_importer_refuses_fails_the_job()
PASS   : TranscribeJobTest::start_from_inside_a_terminal_slot_sends_nothing()
PASS   : TranscribeJobTest::a_relative_midi_path_names_it_and_reads_nothing()
PASS   : TranscribeJobTest::a_done_snapshot_without_a_readable_midi_file()
PASS   : TranscribeJobTest::a_midi_file_without_notes_gives_finished_zero()
PASS   : TranscribeJobTest::a_progress_far_outside_the_range_is_clamped()
PASS   : TranscribeJobTest::a_job_that_never_ends_times_out()
PASS   : TranscribeJobTest::one_request_at_a_time_and_a_late_answer_still_counts()
PASS   : TranscribeJobTest::cleanupTestCase()
Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted, 12151ms
********* Finished testing of TranscribeJobTest *********
```

Ran a second time straight after: `Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted, 12307ms` - the same 18 slots,
nothing order- or timing-dependent.

### Acceptance criterion 1 - the three WP-1032 slots

`submit_posts_the_transcribe_job`, `progress_percent_from_the_snapshot` and `failed_job_reports_the_sidecar_message`
are byte-identical to the committed WP-1032 versions. In `git diff -U0 tests/src/core/TranscribeJobTest.cpp` the
hunks are at the file's top (the comment, the includes and the namespace-level helpers) and from the old line 737
onwards (the old `done` slot and everything after it) - the three slots, old lines 383 to 735, hold no hunk at all.
Their own evidence from this run:

```
QDEBUG : TranscribeJobTest::submit_posts_the_transcribe_job() the submit body was: {"backend":"basicpitch","params":{"audio_path":"./sub dir/../song.wav"},"task":"transcribe"}
PASS   : TranscribeJobTest::submit_posts_the_transcribe_job()
QDEBUG : TranscribeJobTest::progress_percent_from_the_snapshot() the percents in order were: 0, 40, 99, 100, 100, 0, 100, 100, 0, 75, 75
PASS   : TranscribeJobTest::progress_percent_from_the_snapshot()
QDEBUG : TranscribeJobTest::failed_job_reports_the_sidecar_message() {"job_id":"j7","state":"failed","error":{"code":"model","message":"model not downloaded","retryable":false}} -> job j7 failed: model not downloaded
QDEBUG : TranscribeJobTest::failed_job_reports_the_sidecar_message() {"job_id":"j7","state":"failed","error":"boom"} -> job j7 failed
QDEBUG : TranscribeJobTest::failed_job_reports_the_sidecar_message() {"job_id":"j7","state":"failed","error":{"code":"model","message":7}} -> job j7 failed
QDEBUG : TranscribeJobTest::failed_job_reports_the_sidecar_message() {"job_id":"j7","state":"failed"} -> job j7 failed
QDEBUG : TranscribeJobTest::failed_job_reports_the_sidecar_message() {"job_id":"j7","state":"failed","result":{"artifacts":{"midi":"/does/not/exist/x.mid"}}} -> job j7 failed
QDEBUG : TranscribeJobTest::failed_job_reports_the_sidecar_message() {"job_id":"j7","state":"cancelled"} -> job j7 cancelled
PASS   : TranscribeJobTest::failed_job_reports_the_sidecar_message()
```

### Acceptance criterion 2 - `the_done_snapshot_adds_one_note_track`, verbatim

```cpp
	// A real done snapshot over a hand-written 3-note .mid: finished(1) - one
	// track, never a note count - exactly one new instrument track appended
	// after the track that was already there, named after the AUDIO file and not
	// after the .mid, one mixer channel of its own with that same name, one clip
	// at position 0 holding the three notes as the whole ticks of the song's own
	// tempo of 144 BPM, and the tempo, that track and those channels unchanged.
	// A start() afterwards adds no second track.
	void the_done_snapshot_adds_one_note_track()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// A .mid whose own name must not turn up anywhere in the song.
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));
		const QByteArray midiBefore = readFile(midiFile);
		QVERIFY(!midiBefore.isEmpty());

		Song* song = Engine::getSong();
		// 192 ticks per bar at 144 BPM is 115.2 ticks per second; the job and
		// the importer of the song use exactly this tempo and never touch it.
		song->setTempo(144);

		// Something already in the song, which must keep its place, its name,
		// its clip count and its channel settings.
		Track* kept = Track::create(Track::Type::Pattern, song);
		QVERIFY(kept != nullptr);
		kept->setName("keep me");
		// A mixer channel with a setting out of the ordinary, so that "the
		// channels that were there keep their settings" checks a real value.
		const int keptChannel = Engine::mixer()->createChannel();
		MixerChannel* keptMixerChannel = Engine::mixer()->mixerChannel(keptChannel);
		keptMixerChannel->m_name = "the old channel";
		keptMixerChannel->m_volumeModel.setValue(0.25f);

		const auto before = snapshotSong(song);
		QCOMPARE(int(song->getTempo()), 144);

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});

		// The audio file is only ever named here, never opened; its base name is
		// what the new track and its channel are called.
		TranscribeJob job(fake.port(), "/j/take 03.wav");
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the done snapshot never ended the job");

		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 1);
		// Three notes went in, ONE track came out.
		QCOMPARE(finishedSpy.at(0).at(0).toInt(), 1);
		QCOMPARE(progressSpy.count(), 0); // the done snapshot reports nothing
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY(!job.running());
		qDebug().noquote() << QStringLiteral("the real done snapshot over %1 "
			"added %2 track for the audio file \"/j/take 03.wav\" at %3 BPM")
			.arg(midiFile).arg(finishedSpy.at(0).at(0).toInt()).arg(144);

		// Exactly one new track, appended after every track that was there, and
		// those keep their very identity and their clip counts.
		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()),
			static_cast<int>(before.tracks.size()) + 1);
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(tracks[i], before.tracks[i]);
			QCOMPARE(tracks[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		Track* added = tracks[before.tracks.size()];
		QVERIFY(added != kept);
		QCOMPARE(int(added->type()), static_cast<int>(Track::Type::Instrument));
		// named after the audio file, and NOT after the .mid the sidecar wrote
		QCOMPARE(added->name(), QString("take 03"));
		QVERIFY(added->name() != QString("sidecar_output"));

		// The instrument is the one addNoteTrack() gives it, really loaded.
		auto instrumentTrack = static_cast<InstrumentTrack*>(added);
		QCOMPARE(QString::fromUtf8(instrumentTrack->instrument()->descriptor()->name),
			QStringLiteral("tripleoscillator"));

		// Exactly one new mixer channel, at the end of the channel list, with the
		// track's own name, and that track is routed to it.
		const int newChannel = before.channelCount;
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), newChannel + 1);
		QVERIFY(instrumentTrack->mixerChannelModel()->value() != 0);
		QCOMPARE(instrumentTrack->mixerChannelModel()->value(), newChannel);
		QCOMPARE(Engine::mixer()->mixerChannel(newChannel)->m_name,
			QString("take 03"));
		// Every channel that was there keeps its name and its volume.
		for (int channel = 0; channel < before.channelCount; ++channel)
		{
			MixerChannel* old = Engine::mixer()->mixerChannel(channel);
			QCOMPARE(old->m_name, before.channelNames[channel]);
			QCOMPARE(old->m_volumeModel.value(), before.channelVolumes[channel]);
		}

		// Exactly one clip, at position 0, holding all three notes: MIDI
		// division 480 at the default tempo is a tick per 1/960 s, so the notes
		// start at 0 s, 0.15 s and 0.375 s and are each 0.1 s long - 115.2 ticks
		// per second makes that (0,12), (17,12) and (43,12), and the velocity 90
		// of 127 becomes volume 71.
		QCOMPARE(added->numOfClips(), 1);
		QCOMPARE(added->getClips().front()->startPosition().getTicks(), 0);
		const auto expected = std::vector<NoteTicks>{
			{0, 12, 60, 71}, {17, 12, 64, 71}, {43, 12, 71, 71}};
		const auto mismatch = noteMismatch(added, expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());

		// The tempo of the song is never changed, and what was already there is
		// exactly what it was.
		QCOMPARE(int(song->getTempo()), 144);
		QCOMPARE(kept->name(), QString("keep me"));
		QCOMPARE(kept->numOfClips(), 0);
		QCOMPARE(keptMixerChannel->m_name, QString("the old channel"));
		QCOMPARE(keptMixerChannel->m_volumeModel.value(), 0.25f);
		QCOMPARE(readFile(midiFile), midiBefore); // the .mid is only ever read

		// One terminal signal per job, and no second track: a start() after the
		// job ended - and one from inside the finished() slot, see the slot with
		// that name - asks for nothing and adds nothing.
		const int tracksAfter = static_cast<int>(song->tracks().size());
		const int channelsAfter = static_cast<int>(Engine::mixer()->numChannels());
		job.start();
		pumpEventsFor(600);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(failedSpy.count(), 0);
		QVERIFY(!job.running());
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksAfter);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsAfter);
	}
```

and its line from the run:

```
QDEBUG : TranscribeJobTest::the_done_snapshot_adds_one_note_track() the real done snapshot over /tmp/TranscribeJobTest-WRKzzf/sidecar_output.mid added 1 track for the audio file "/j/take 03.wav" at 144 BPM
PASS   : TranscribeJobTest::the_done_snapshot_adds_one_note_track()
```

### Acceptance criterion 3 - the other cases, each with its own output

A `.mid` without a single note (`a_midi_file_without_notes_gives_finished_zero`, kept from WP-1032 and extended):
`finished(0)`, `failedSpy.count() == 0`, and afterwards the track count, the channel count, every track pointer and
clip count, every channel name and volume and the tempo are all exactly what they were.

```
QDEBUG : TranscribeJobTest::a_midi_file_without_notes_gives_finished_zero() a .mid without notes gave finished(0) for /tmp/TranscribeJobTest-MRQqvZ/empty.mid
PASS   : TranscribeJobTest::a_midi_file_without_notes_gives_finished_zero()
```

A `.mid` the importer refuses (`a_midi_file_the_importer_refuses_fails_the_job`) - division 1, one note at tick
100000000, which `readMidiNotes()` still accepts and `addNoteTrack()` does not:

```
		QVERIFY(writeFile(midiFile, midiFileOf(farAwayNoteEvents(), 1)));
		...
		QCOMPARE(run.finishedSpy.count(), 0);
		QCOMPARE(run.failedSpy.count(), 1);
		QCOMPARE(run.failedSpy.at(0).at(0).toString(),
			QString("note 1 is too far into the song"));
		QVERIFY(!run.job.running());
		// then: same track pointers and clip counts, same channel count, names and
		// volumes, same tempo, the .mid bytes unchanged, and a start() afterwards
		// asks for nothing and adds nothing
QDEBUG : TranscribeJobTest::a_midi_file_the_importer_refuses_fails_the_job() /tmp/TranscribeJobTest-QkTjod/far_away.mid ended with: note 1 is too far into the song
PASS   : TranscribeJobTest::a_midi_file_the_importer_refuses_fails_the_job()
```

The track name for the five `audioFile` shapes (`the_track_name_comes_from_the_audio_file`) - each case asserts the new
track's name, its own new mixer channel's name, and that neither is the `.mid`'s base name:

```
		const QList<Case> cases = {
			{"/j/take 03.wav", "take 03"},
			{"take.02.wav", "take"},
			{".hidden.wav", "transcription"},
			{"/j/sub dir/", "transcription"},
			{QString(), "transcription"},
		};
QDEBUG : TranscribeJobTest::the_track_name_comes_from_the_audio_file() the audio file "/j/take 03.wav" named the track and its channel "take 03"
QDEBUG : TranscribeJobTest::the_track_name_comes_from_the_audio_file() the audio file "take.02.wav" named the track and its channel "take"
QDEBUG : TranscribeJobTest::the_track_name_comes_from_the_audio_file() the audio file ".hidden.wav" named the track and its channel "transcription"
QDEBUG : TranscribeJobTest::the_track_name_comes_from_the_audio_file() the audio file "/j/sub dir/" named the track and its channel "transcription"
QDEBUG : TranscribeJobTest::the_track_name_comes_from_the_audio_file() the audio file "" named the track and its channel "transcription"
PASS   : TranscribeJobTest::the_track_name_comes_from_the_audio_file()
```

The same `.mid` at a second song tempo (`the_same_midi_at_a_second_song_tempo`, 90 BPM = 72 ticks per second, rule 7's
second row), and the tempo is still 90 after the job:

```
QDEBUG : TranscribeJobTest::the_same_midi_at_a_second_song_tempo() the same .mid at 90 BPM gave (0,7,60,71) (11,7,64,71) (27,7,71,71)
PASS   : TranscribeJobTest::the_same_midi_at_a_second_song_tempo()
```

Notes from three different MIDI channels in one clip of one track
(`notes_of_three_midi_channels_become_one_clip`; fixture `threeChannelNoteEvents()` puts the same three notes on
channels 0, 5 and 11, and the clip comes out exactly as for channel 0):

```
QDEBUG : TranscribeJobTest::notes_of_three_midi_channels_become_one_clip() the channels 0, 5 and 11 of /tmp/TranscribeJobTest-CQTfIp/three_channels.mid all landed in the one clip of the track "three channels" as (0,12,60,71) (17,12,64,71) (43,12,71,71)
PASS   : TranscribeJobTest::notes_of_three_midi_channels_become_one_clip()
```

A second job adds a second track (`a_second_job_adds_a_second_track`) - two jobs over the same `.mid`, the first
track still the same object with its one clip and its own channel, the second one appended after it on a second new
channel, both clips holding the three notes:

```
QDEBUG : TranscribeJobTest::a_second_job_adds_a_second_track() two jobs gave the tracks "first take" and "second take" on channels 5 and 6
PASS   : TranscribeJobTest::a_second_job_adds_a_second_track()
```

A `start()` after `finished()` adds no second track - asserted twice: at the end of
`the_done_snapshot_adds_one_note_track` (track and channel counts compared after `job.start()` + 600 ms of events),
and in `start_from_inside_a_terminal_slot_sends_nothing`, where the `start()` runs from inside the `finished()` slot
itself (`finished(1)`, one track and one channel more than before, and the same counts after the event stretch, the
track at that index named "one note" with its one clip):

```
PASS   : TranscribeJobTest::start_from_inside_a_terminal_slot_sends_nothing()
```

### Acceptance criterion 4 - the WP-1032 harness is still there

`FakeSidecar` still listens on a `QTcpServer` on `QHostAddress::LocalHost` with an OS-picked port and records every
request; every `.mid` fixture is written into a `QTemporaryDir` by `writeFile()`/`midiFileOf()`. `grep -c` in the
committed test file: `QTcpServer` 4, `QTemporaryDir` 12.

### Out of scope - not touched

No CMake file changed (`src/core/CMakeLists.txt` and `tests/CMakeLists.txt` are byte-identical to the base, both lines
were already there from WP-1032). No pitch range, no `QPointer` guard, no GUI, no `launchSidecar`, no `QProcess`;
`NoteImport`, `MidiFileReader`, `AiSidecarClient`, `StemSplitJob`, `Song`, `Track`, `TrackContainer` and `Mixer` are
untouched; no tempo, time-signature, quantize, transpose or filter step was added anywhere.

```
$ git status --short
 M include/TranscribeJob.h
 M src/core/TranscribeJob.cpp
 M tests/src/core/TranscribeJobTest.cpp
?? TASKS/WP-1043-transcribejob-notes-become-one.md
```

### PROPOSE

Nothing outside scope needed to change.
