---
id: WP-1032
title: TranscribeJob - follow one audio-to-MIDI sidecar job and report the notes it produced
phase: B
status: ready
depends_on: [WP-1005, WP-1031]
estimate_agent_hours: 1
human_review: none
touches: [include/TranscribeJob.h, src/core/TranscribeJob.cpp, src/core/CMakeLists.txt, tests/src/core/TranscribeJobTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Phase B of the plan (`dz/docs/PLAN.md`) ends at "drop a song in -> split -> transcribe the bass -> play it on a
synth". The splitting half is on `main` as `StemSplitJob` (WP-1011): an object that submits a sidecar job, follows it
from a timer so the GUI thread stays free, and reports progress. The transcribing half needs the same shape, and this
is package 1 of three for it. **This package only follows the job**: it submits the transcription job, polls it, and
when it is done it reads the MIDI file the sidecar wrote and reports how many notes that file holds. Putting those
notes into the song is the next package (WP-1032 part 2), and the crash guard for a job destroyed in the middle of a
request is part 3. Do not do their work here; a package that ends with an answer the caller can use is a complete
package, and `finished(int notes)` is that answer.

Existing code this package reuses (read it first, do not reimplement it):
- `include/StemSplitJob.h` + `src/core/StemSplitJob.cpp` - the sibling with the same shape (job, poll, timeout,
  terminal states, `done` branch, one terminal signal). Match its style; your class is smaller because it adds
  nothing to the song.
- `include/AiSidecarClient.h` (WP-1005) - call `submitJob()` and `jobStatus()` exactly as declared, with their
  default `timeoutMs`, and let them report their own error strings.
- `include/MidiFileReader.h` (WP-1031) - `readMidiNotes(path, &error)` returns
  `std::optional<std::vector<MidiFileNote>>`, or nothing with its own message when the file is refused.
- the fake-sidecar set-up of `tests/src/core/StemSplitJobTest.cpp` / `tests/src/core/AiSidecarClientTest.cpp`
  (a `QTcpServer` on 127.0.0.1 answering the next canned response) and the engine set-up of
  `tests/src/tracks/AutomationTrackTest.cpp`.

Sidecar protocol (captured from the real sidecar in WP-1005/WP-1026 - invent nothing beyond it):
```
POST /jobs    body {"backend": <id>, "task": <id>, "params": {...}}   -> HTTP 202 {"job_id": <id>}
GET  /jobs/<job_id>                                                   -> HTTP 200 job snapshot
```
For a transcription the ids are the backend `basicpitch` and the task `transcribe`, and the job's parameter naming
the file is `audio_path` (WP-1011 used `input` for the splitter; that name was wrong and WP-1026 fixed it - use
`audio_path`). A job snapshot is a JSON object with `job_id`, `backend`, `task`, `state` (one of `queued`, `running`,
`cancelling`, `done`, `failed`, `cancelled`), `progress` (a number 0..1 or null) and, when it has them, `result` and
`error` (an object with `code` and `message`). A real `done` snapshot of a transcription looks like this - `raw_dir`
really is `null`, and the MIDI file is nested under `artifacts`:
```json
{"state":"done","progress":1.0,"result":{"artifacts":{"midi":"/j/transcription.mid"},
 "raw_dir":null,"provenance_file":"/j/provenance.json"}}
```

Pitfalls (measured on this base):
- A local variable named `progress` in `poll()` does not compile: the member signal of the same name is what
  `emit progress(...)` looks up, so name the local something else.
- Raw string literals inside a QtTest class body break moc 5.15 here; write the JSON fixtures as ordinary escaped
  strings.
- Every client call keeps processing events while it waits, so a fake sidecar in the test thread works and the test
  waits by processing events (`QCoreApplication::processEvents` in a loop with a deadline), never by sleeping.
- A hand-written standard-MIDI fixture must count each delta **from the previous event**, not from the previous
  note's start: writing the next note's delta from `start - previous_start` silently shifts every note after the
  first.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
(The hidden check's scope rule allows exactly these 5 paths and `TASKS/WP-1032-*.md` - the task file with the
handoff filled is expected in the commit.)
- `include/TranscribeJob.h` (new) - the class below. Include guard `LMMS_TRANSCRIBE_JOB_H`, GPL header like
  `include/StemSplitJob.h`, `Q_OBJECT` in the class, and the namespaces spelled as two nested blocks,
  `namespace lmms {` and `namespace ai {`, not `namespace lmms::ai`. Include `<QElapsedTimer>`, `<QObject>`,
  `<QString>`, `<QTimer>` and `"lmms_export.h"`; no widget or dialog header (checked: `QWidget`, `QApplication`,
  `QMessageBox` and `MainWindow.h` do not appear in either new file).
- `src/core/TranscribeJob.cpp` (new) - the implementation.
- `src/core/CMakeLists.txt` - ONE added line `	core/TranscribeJob.cpp` at its sorted place (the list is sorted
  case-insensitively; on current `main` that is between `	core/TrackContainer.cpp` and
  `	core/UpgradeExtendedNoteRange.h`). Add a line, change none, and add yours only once.
- `tests/src/core/TranscribeJobTest.cpp` (new) - QtTest class `TranscribeJobTest`,
  `QTEST_GUILESS_MAIN(TranscribeJobTest)`, the four slots named under Acceptance criteria. A `.mid` fixture is
  written into a `QTemporaryDir` (never a fixed path), the fake sidecar is a `QTcpServer` on 127.0.0.1 on a port the
  OS picked. The test looks at the song to prove nothing is added to it, so it needs `Engine::init(true)` in
  `initTestCase` and `Engine::destroy()` in `cleanupTestCase`. No real sidecar, no network beyond 127.0.0.1.
- `tests/CMakeLists.txt` - ONE added line `	src/core/TranscribeJobTest.cpp` at its sorted place (on current
  `main` directly after `	src/core/TimelineTest.cpp`). Add yours exactly once; the list stays sorted.

### Interface (exact)
```cpp
namespace lmms {
namespace ai {

class LMMS_EXPORT TranscribeJob : public QObject
{
	Q_OBJECT
public:
	TranscribeJob(int port, const QString& audioFile, QObject* parent = nullptr);

	void setPollInterval(int milliseconds);
	int pollInterval() const;
	void setJobTimeout(int milliseconds);
	int jobTimeout() const;

	void start();
	bool running() const;

signals:
	void progress(int percent);
	void finished(int notes);
	void failed(const QString& error);
};

} // namespace ai
} // namespace lmms
```
The four accessors may be defined inline in the class or out of line - the signatures above are what matters. The
private part is yours. The constructor stores the port, the path and the parent and changes nothing else:
`pollInterval()` is `500`, `jobTimeout()` is `300000`, `running()` is false, and no request is sent. Both timers are
single shot - visible to the check, because a repeating timer would fire again inside a status request that is still
open and put a second request out. That the job was started once is your own state, kept apart from `running()`:
once the job is over `running()` is false again and `start()` still does nothing (rule 8).

### Behaviour (normative)
The job talks to a sidecar that is already running; this class never starts or stops one. Everything runs on the
thread that owns the object; the only waiting is inside `AiSidecarClient`, one bounded request at a time: neither new
file mentions `QThread`, `sleep`, `msleep` or `waitFor` anywhere, including in comments.
Checked in the source (the check reads these files with their comments removed, so a comment saying why something
is not called is fine, the code may not name it): the implementation may not contain `jobResult(`, `launchSidecar(`,
`QProcess`, `addNoteTrack(`, `Engine::getSong` or `NoteImport`, and NEITHER new file may contain `setPitchRange`,
`min_hz`, `max_hz`, `QWidget`, `QApplication`, `QMessageBox` or `MainWindow.h`. `submitJob(`, `jobStatus(`,
`readMidiNotes(` and `QDir::isAbsolutePath` do appear in the implementation.

1. `start()` - if `start()` was already called once (the job is still running, or already over however it ended), do
   nothing at all: no second submit and the clock is not restarted. Otherwise the job is running from now on, its own
   clock starts here, and a **0 ms single-shot timer** is armed: `start()` itself sends no request and waits for
   nothing - it returns with nothing sent, and `running()` is true. What the contract asks for is that deferral -
   the submit goes out on the next pass of the event loop; whether that timer's interval is written as `0` or as
   `1` ms is NOT observable and is not part of the contract (no probe can tell the two apart: the submit round trip
   alone already takes about a millisecond, measured). The clock of rule 4 runs from this call, not from
   the submit, and no deadline is checked before the submit: if no event loop runs for longer than the whole timeout,
   the submit still goes out and the first poll after it ends the job with the timeout message (one request in all).
2. When that timer fires, submit: `submitJob(port, "basicpitch", "transcribe", params, &jobId, &error)` with the
   client's default timeout. `params` is a JSON object with exactly ONE key, `audio_path`, whose value is the audio
   file path **exactly as it was given to the constructor** - a relative path stays relative, nothing is cleaned,
   absolutized or resolved. So the body is
   `{"backend": "basicpitch", "task": "transcribe", "params": {"audio_path": "<audio file path as given>"}}`.
   Nothing here opens, reads or writes `audioFile`; an empty path is sent as an empty `audio_path`.
   If `submitJob` returns false, the job is over: `failed(<the message submitJob set>)` unchanged - for a port
   outside `1..65535` that is `invalid sidecar port 0`, for a 202 answer without a usable `job_id` it is
   `missing job_id in /jobs`, for a 202 whose body is not a JSON object it is `invalid JSON from /jobs`, and for
   a POST the sidecar answers HTTP 400 with
   `{"error": {"code": "bad_input", "message": "no such file"}}` it is `bad_input: no such file` - and no status
   request is ever sent.
3. Polling: after a successful submit, and after every status answer, re-arm the poll timer for the value
   `pollInterval()` has at that moment (a value set while the job runs counts from the next re-arm), so at least that
   long passes between two status requests. Re-arm only once the answer came back: do not arm it before the request
   goes out and do not use a repeating timer, because the request itself keeps processing events while it waits - so
   while one status request is still open no other request may be out (a sidecar answering 500 ms late sees exactly
   two requests, the submit and that one, when it answers). Each poll sends exactly ONE
   `jobStatus(port, <job id>, &status, &error)` with the client's default timeout and reads the snapshot itself -
   `jobResult()` is not used, because it would ask for the same snapshot a second time. The path of that request is
   the job id the submit answered, e.g. `GET /jobs/j7 HTTP/1.1`.
4. Before every status request - and only there - check the job's deadline: the job has timed out when **more
   than** `jobTimeout()` milliseconds have gone by since `start()`, and it is then over with
   `sidecar job timed out after <jobTimeout> ms`, `<jobTimeout>` the timeout in effect at that moment, e.g.
   `sidecar job timed out after 250 ms`. The clock is read in whole milliseconds - the reference asks
   `m_clock.hasExpired(m_jobTimeoutMs)`, Qt's own read, which means "more than" - so which side a poll landing on
   the exact millisecond is on is NOT observable and not part of the contract. What is: with a timeout of `0` the
   submit always goes out, the job then ends with `sidecar job timed out after 0 ms`, and no notes are ever read;
   the number of requests there is `1` or `2` (measured on this base: `1` in 20 of 20 runs, because the submit round
   trip itself already takes a millisecond - a poll inside that first millisecond honestly sends one status request
   and times out at the next). A **negative** `jobTimeout()` is unspecified (Qt's read is not monotonic there:
   measured `hasExpired(-1)` false after 3 ms), so pass `0` or a positive number. The deadline is not looked at
   again once the request is out, and no timer of its own watches it: an answer that arrives after the deadline is
   handled by rules 5 to 7 as usual - a late `done` still emits `finished()` with its note count, and a late
   `running` still emits its progress, then the NEXT poll times out.
5. If a status request fails, the job is over with `failed(<the message jobStatus set>)` unchanged - e.g. a sidecar
   that answers HTTP 500 with `{"error": {"code": "backend_down", "message": "basicpitch is not running"}}` gives
   `backend_down: basicpitch is not running`, and a 404 whose body is not an error object gives
   `HTTP 404 from /jobs/j7`. No further request is sent.
6. What the snapshot decides, in THIS order, on its `state` string and nothing else:
   1. `"done"` - take `result`; if it is not a JSON object the job is over with `no result for job <job id>`. In that
      object the transcriber's MIDI file is the `midi` key **inside the `artifacts` object**: with no `artifacts`
      object (absent, `null` or not an object), with no `midi` key, with a `midi` that is not a string, or with an
      empty-string `midi`, the job is over with `no MIDI file for job <job id>`. Otherwise the value is used exactly
      as the sidecar sent it and only if it is an absolute path: a relative one (`incwd.mid`, `./incwd.mid`,
      `sub/incwd.mid`, `.`) ends the job with
      `artifacts.midi must be an absolute path: <that path, unchanged>` - it is never looked for in the directory
      this process runs from, because a sidecar started with a relative `--jobs-dir` answers with relative paths and
      this class does not guess which directory they are relative to. Otherwise `readMidiNotes(<path>, &e)`: if it
      returns nothing the job is over with `failed(<e>)`, the reader's message unchanged - e.g.
      `cannot read /j/nope.mid` for a missing file or for a directory, and `not a SMF file` for a file that is not a
      standard MIDI file. Otherwise `finished(<how many notes readMidiNotes returned>)`: `finished(3)` for three
      notes, `finished(1)` for one, and `finished(0)` for a file without a single note - zero notes is a stated
      outcome, not a failure. **Nothing is added to the song**: no track, no clip and no mixer channel appears, and
      everything already in the song - tracks, clips, mixer channels, the tempo - stays exactly as it was.
   2. `"failed"` - over, with `job <job id> failed: <message>` when the snapshot's `error` is an object whose
      `message` is a string, and with `job <job id> failed` when it is not (no `error` at all, `error` a plain
      string, or a `message` that is not a string).
   3. `"cancelled"` - over, with `job <job id> cancelled`.
   4. anything else - `queued`, `running`, `cancelling`, an unknown state string, or no `state` at all: the job is
      still going; report its progress (rule 7) and poll again.
   The `state` decides, not the presence of a `result`: a snapshot carrying a full `done`-shaped `result` whose
   `state` is `running` does NOT finish the job, and a snapshot whose `state` is `failed` does not succeed even if it
   carries a `result` object.
7. `progress(int percent)`: emitted only for a snapshot that was not terminal (rule 6.4) and whose `progress` is a
   JSON number. The percent is that number times 100, **clamped into `0..100` first and only then converted** to an
   integer by truncation toward zero, so a value a sidecar could never send but might - `1e300` - cannot overflow
   the conversion: `0` -> `0`, `0.4` -> `40`, `0.999` -> `99`, `1` -> `100`, `1.5` -> `100`, `-0.5` -> `0`, `1e18` ->
   `100`, `1e300` -> `100`, `-1e300` -> `0`. (For a number that fits in an `int` clamping first or last gives the
   same percent; the values outside `int` are what the order is for.) A `progress` that is missing, `null` or not a
   number (e.g. `"50%"`) emits nothing. A terminal snapshot emits no `progress`, not even with `"progress": 1`.
8. One terminal signal per job. `finished()` or `failed()` is emitted exactly once, never both, and by then the job
   is over: `running()` is already false at the moment the signal is delivered, no further request is sent (not one -
   the check also waits 600 ms after the signal and counts), and a later `start()` does nothing, including a
   `start()` called from INSIDE the `finished()` or `failed()` slot: "was this object ever started" is your own state
   and is not the same thing as `running()`, which is false again the moment the job is over. Whether you stop your
   timers there is not observable and is not required: by rule 3 no timer of yours is still waiting to fire when a
   job ends, so "no further request" is the whole contract. This holds for EVERY way a job can end, not just for
   success: a submit that failed (rule 2), a status request that failed (rule 5), any terminal snapshot of rule 6 and
   the timeout of rule 4 all leave `running()` false when `failed()` arrives, send nothing more, and a later
   `start()` adds no request and no second signal.
9. Nothing is added to the song and no other object is touched, in every branch - this package only reports. Do not
   call `addNoteTrack`, do not use `Engine::getSong()` for anything but reading the song in your own test, and do not
   add a pitch-range setter: both are later packages.

### Acceptance criteria
- [x] `tests/src/core/TranscribeJobTest.cpp` has these four slots (exact names), each proving what its section says:
      `submit_posts_the_transcribe_job` (the POST body with `basicpitch` / `transcribe` / `audio_path`, and that
      `start()` had sent nothing yet when it returned), `progress_percent_from_the_snapshot` (the percents of rule 7
      in order, and that a missing / `null` / non-number progress emits nothing),
      `failed_job_reports_the_sidecar_message` (a snapshot that ended the job -> exactly the message rule 6 says,
      nothing added, no more requests), `the_done_snapshot_reports_the_notes_and_adds_nothing` (a real `done`
      snapshot over a `.mid` fixture -> `finished(<notes>)`, and the song's track and channel counts unchanged).
      Paste the test run.
- [x] Your test also shows: a `midi` path that is not absolute (over a `.mid` that a relative path WOULD find in the
      current directory) ending with `artifacts.midi must be an absolute path: ` plus that path; a `.mid` that cannot
      be read and one that is not a MIDI file, both with the reader's own message; a `.mid` without notes giving
      `finished(0)`; a `progress` far outside the range (`1e300` and `-1e300`) giving `100` and `0`; a `start()` from
      inside the `finished()` slot sending nothing more; and a job that never reaches a terminal state ending with
      the timeout message (use a timeout like `250` ms with a job that keeps answering `running` - do not pin how
      many requests the timeout took, and do not pin the request count of a `0` timeout, see rule 4). Paste them.
- [x] `QT_QPA_PLATFORM=offscreen $B/tests/TranscribeJobTest` passes every slot (paste the output).
- [x] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Nothing is put into the song: no `addNoteTrack`, no instrument track, no MIDI clip, no mixer channel, no track
  name, no tempo rule. The next package of WP-1032 does that on top of this one.
- No pitch range: no `setPitchRange`, no `min_hz` / `max_hz`, no `opts` key in the submit body - `params` has the one
  key `audio_path`. A later package adds the range.
- No crash guard for a job destroyed while a request is open (`QPointer` checks, a local job id). Do not add one and
  do not test deleting the job mid-request: that is the third package of WP-1032, and deleting the job inside one of
  your own slots is out of scope here.
- No GUI: no widget, no dialog, no job panel, no right-click action, no `MainWindow`, no `src/gui/` file.
- Do not start, stop or restart the sidecar: `launchSidecar` is not called and no `QProcess` appears in the new
  files. The caller owns the sidecar and passes its port.
- No cancel, no retry, no resume, no job id kept across jobs, no `deleteLater`, no thread of any kind, no CLI action.
- Nothing except the 5 files above: no change to `AiSidecarClient`, `MidiFileReader`, `NoteImport`, `StemSplitJob`,
  `Song`, `TrackContainer`, `main.cpp` or any CMake file other than the two lines above. No new dependency.

## Git
- Branch `wp-1032-transcribejob-follow-one-transcription` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1032: TranscribeJob - follow one audio-to-MIDI job and report its notes`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1032-transcribejob-follow-one-transcription.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was written
Exactly the five files of the task file, nothing else:

```
$ git status --short            # before the commit
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1032-transcribejob-follow-one-transcription.md
?? include/TranscribeJob.h
?? src/core/TranscribeJob.cpp
?? tests/src/core/TranscribeJobTest.cpp

$ git diff --stat
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
```

`include/TranscribeJob.h` - guard `LMMS_TRANSCRIBE_JOB_H`, GPL header like `StemSplitJob.h`, `Q_OBJECT`, two nested
namespace blocks, includes exactly `<QElapsedTimer> <QObject> <QString> <QTimer> "lmms_export.h"`, the interface of
the spec verbatim, private part modelled on the sibling (two single-shot `QTimer`s, a `QElapsedTimer`, the job id, and
`m_started` kept apart from `m_running`).
`src/core/TranscribeJob.cpp` - `submit()` posts `basicpitch`/`transcribe` with the one key `audio_path`; `poll()`
checks `m_clock.hasExpired(m_jobTimeoutMs)` before the request, reads the snapshot with `jobStatus()`, decides on
`state`, takes `result.artifacts.midi`, requires `QDir::isAbsolutePath()`, counts with `readMidiNotes()`, and ends
through `finishWith()`/`failWith()` with `m_running = false` before the emit.
The CMake lines are one each, at their sorted places, added once (`grep -c TranscribeJob` is `1` in both files).

### Criterion 4: build warning-free and every unit test passes
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "EXIT=$?"                     # the --test run of the fresh build
EXIT=0
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1032-transcribejob-follow-one-transcription/build/lzb.lie40L
$ grep -c "warning:" "$B/lz_build.log"
0
$ grep "tests passed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 38
```
The new test is in that suite and ran in it:
```
$ grep TranscribeJob "$B/lz_build.log"
[ 54%] Linking CXX executable TranscribeJobTest
[100%] Built target TranscribeJobTest
      Start 37: TranscribeJobTest
36/38 Test #37: TranscribeJobTest ................   Passed   11.83 sec
```
Re-running the same tree into the same dir (`--out "$B"`) again exits 0 with empty stderr.

### Criteria 1-3: `QT_QPA_PLATFORM=offscreen $B/tests/TranscribeJobTest`
Two independent runs, both complete (13 slots, the four required ones named in the spec first):

```
********* Start testing of TranscribeJobTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : TranscribeJobTest::initTestCase()
PASS   : TranscribeJobTest::submit_posts_the_transcribe_job()
PASS   : TranscribeJobTest::progress_percent_from_the_snapshot()
PASS   : TranscribeJobTest::failed_job_reports_the_sidecar_message()
PASS   : TranscribeJobTest::the_done_snapshot_reports_the_notes_and_adds_nothing()
PASS   : TranscribeJobTest::start_from_inside_a_terminal_slot_sends_nothing()
PASS   : TranscribeJobTest::a_relative_midi_path_names_it_and_reads_nothing()
PASS   : TranscribeJobTest::a_done_snapshot_without_a_readable_midi_file()
PASS   : TranscribeJobTest::a_midi_file_without_notes_gives_finished_zero()
PASS   : TranscribeJobTest::a_progress_far_outside_the_range_is_clamped()
PASS   : TranscribeJobTest::a_job_that_never_ends_times_out()
PASS   : TranscribeJobTest::one_request_at_a_time_and_a_late_answer_still_counts()
PASS   : TranscribeJobTest::cleanupTestCase()
Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 11570ms
```
(second run: `Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 11376ms`, same 13 PASS lines.)

`submit_posts_the_transcribe_job` - the constructor sent nothing, `start()` returned with `fake.requestCount() == 0`
and `running()` true, and the POST body that then went out was
```
the submit body was: {"backend":"basicpitch","params":{"audio_path":"./sub dir/../song.wav"},"task":"transcribe"}
```
`params` has exactly the one key and the path reaches the sidecar untouched (a `.` and a `..` kept). The poll was
`GET /jobs/j7 HTTP/1.1`, the id the submit answered. The failed submits answer the client's own message with no
status request ever sent: `invalid sidecar port 0`, `missing job_id in /jobs`, `invalid JSON from /jobs`, and a 400
POST gives `bad_input: no such file` (`requestCount() == 1` in each of those cases). A second `start()` after the job
was over added nothing over 600 ms of processing events.

`progress_percent_from_the_snapshot` - 15 snapshots in order, the percents that came out:
```
the percents in order were: 0, 40, 99, 100, 100, 0, 100, 100, 0, 75, 75
```
That is `0` -> 0, `0.4` -> 40, `0.999` -> 99, `1` -> 100, `1.5` -> 100, `-0.5` -> 0, `1e18` -> 100, `1e300` -> 100
(state `cancelling`), `-1e300` -> 0, `0.75` with no `state` -> 75, `0.75` with state `working` -> 75; the `null`, the
`"50%"` and the missing `progress` emitted nothing, and the final `cancelled` with `"progress": 1` emitted nothing.
The snapshot carrying a full `done`-shaped `result` with `state: running` did not finish the job: `finished` count 0,
one submit plus one request per snapshot (`requestCount() == 16`).

`failed_job_reports_the_sidecar_message` - a rejected status request gives exactly the client's message
(`backend_down: basicpitch is not running`), a 404 with a non-error body gives `HTTP 404 from /jobs/j7`, a sidecar
that stopped answering gives `cannot reach http://127.0.0.1:<port>/jobs/j7`, and every terminal snapshot gives the
message rule 6 says:
```
{...,"state":"failed","error":{"code":"model","message":"model not downloaded","retryable":false}} -> job j7 failed: model not downloaded
{...,"state":"failed","error":"boom"}                    -> job j7 failed
{...,"state":"failed","error":{"code":"model","message":7}} -> job j7 failed
{...,"state":"failed"}                                  -> job j7 failed
{...,"state":"failed","result":{"artifacts":{"midi":"/does/not/exist/x.mid"}}} -> job j7 failed
{...,"state":"cancelled"}                               -> job j7 cancelled
```
After every one of them: `finished` 0, `failed` 1, `running()` false, `requestCount()` still 2 after 200-600 ms more,
a later `start()` adds no request and no second signal, and the song's track count, mixer channel count and tempo are
unchanged.

`the_done_snapshot_reports_the_notes_and_adds_nothing` - the real snapshot shape (`raw_dir: null`, the MIDI nested
under `artifacts`) over a hand-written 3-note `.mid` in a `QTemporaryDir`:
```
the real done snapshot over /tmp/TranscribeJobTest-WAvOGR/transcription.mid reported 3 notes
```
`finished(3)`, one signal, `failed` 0, progress 0 (a terminal snapshot reports nothing), `requestCount() == 2`, and
the song's tracks, mixer channels and tempo exactly as before, including the track created before the job - its
`numOfClips()` still 0. The `.mid` bytes are identical afterwards (only ever read). `start()` called after the signal
sent nothing over 600 ms.

The extra cases the second criterion asks for:
```
a_relative_midi_path_names_it_and_reads_nothing (the CWD is set to a directory that really holds
incwd.mid and sub/incwd.mid, three notes each, so a relative path WOULD be found):
  artifacts.midi "incwd.mid"     -> artifacts.midi must be an absolute path: incwd.mid
  artifacts.midi "./incwd.mid"   -> artifacts.midi must be an absolute path: ./incwd.mid
  artifacts.midi "sub/incwd.mid" -> artifacts.midi must be an absolute path: sub/incwd.mid
  artifacts.midi "."             -> artifacts.midi must be an absolute path: .
  (each: finished 0, failed exactly 1, no third request after 600 ms, song unchanged)

a_done_snapshot_without_a_readable_midi_file:
  result absent / result not an object          -> no result for job j7
  artifacts absent, null, or a string           -> no MIDI file for job j7
  artifacts with no midi / "" / 7 / null        -> no MIDI file for job j7
  /no/such/dir/transcription.mid                -> cannot read /no/such/dir/transcription.mid
  the temporary directory itself                -> cannot read /tmp/TranscribeJobTest-ddSeQl
  a file that is not a SMF file                 -> not a SMF file
  (the last three are readMidiNotes()'s own messages, unchanged; requestCount() stays 2)

a_midi_file_without_notes_gives_finished_zero:
  a .mid whose only track holds the end-of-track event -> finished(0), failed 0

a_progress_far_outside_the_range_is_clamped:
  1e300 -> 100, -1e300 -> 0

a_job_that_never_ends_times_out (job that keeps answering running):
  setJobTimeout(250): "a job that never ended timed out after 12 requests: sidecar job
                      timed out after 250 ms"  (the request count is only printed, not pinned;
                      nothing more was asked in 600 ms after it, a later start() added nothing)
  setJobTimeout(0):  finished 0, failed 1 "sidecar job timed out after 0 ms", and the request
                     count was accepted as 1 or 2 - not pinned, per rule 4

start_from_inside_a_terminal_slot_sends_nothing: a listener attached to failed() and, in the second
case, to finished() calls job.start() from inside the emit; running() was already false at that moment,
and 600 ms later requestCount() was still 2 and the signal count still 1.
```
`one_request_at_a_time_and_a_late_answer_still_counts` keeps the rule-3 guard: with the status answer held 300 ms
and a 20 ms poll interval, the sidecar saw exactly 2 requests, the late `running` still emitted `40`, and the next
poll ended the job with `sidecar job timed out after 100 ms`.

### Scope checks on the new files
```
$ grep -nE "jobResult\(|launchSidecar\(|QProcess|addNoteTrack\(|Engine::getSong|NoteImport|setPitchRange|min_hz|max_hz|QWidget|QApplication|QMessageBox|MainWindow\.h|QThread|sleep|msleep|waitFor" include/TranscribeJob.h src/core/TranscribeJob.cpp
(no output in either file)
$ grep -c -E "submitJob\(|jobStatus\(|readMidiNotes\(|QDir::isAbsolutePath" src/core/TranscribeJob.cpp
4
```
No crash guard was added (`QPointer` is deliberately absent - that is part 3), nothing is put into the song, no pitch
range, no GUI, no sidecar launching, no thread. The test's engine set-up is `Engine::init(true)` /
`Engine::destroy()`; the song is only read there and in the test.

### Notes
- The timeout check uses `m_clock.hasExpired(m_jobTimeoutMs)` as rule 4 asks. Note for whoever owns `StemSplitJob`
  later: that sibling writes `m_clock.elapsed() >= m_jobTimeoutMs`, which differs at exactly `jobTimeout()`
  milliseconds and would end a `0` timeout before the submit. PROPOSE: align it in a separate package; it was not
  touched here.
- The `.mid` fixtures are hand-written bytes (header + one MTrk). The delta of each event counts from the previous
  event, per the pitfall in the task file; a one-note and a three-note file plus an empty one are enough to tell
  `finished(1)`, `finished(3)` and `finished(0)` apart.
- No `BLOCKED:`; no new dependency; nothing outside the five files; not pushed, not merged.

### Git
Branch `wp-1032-transcribejob-follow-one-transcription` from the integration base `7ab5c7043`, one commit
`WP-1032: TranscribeJob - follow one audio-to-MIDI job and report its notes`, explicit paths staged.

