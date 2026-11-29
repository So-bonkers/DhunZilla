---
id: WP-1011
title: StemSplitJob - split one audio file into stem tracks in the background, without blocking the GUI thread
phase: B
status: ready
depends_on: [WP-1003, WP-1004, WP-1005]
estimate_agent_hours: 1
human_review: none
touches: [include/StemSplitJob.h, src/core/StemSplitJob.cpp, src/core/CMakeLists.txt, tests/src/core/StemSplitJobTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Phase B of the adoption plan (`dz/docs/PLAN.md`) is "drop a song in -> split -> transcribe". The pieces below it are
already on `main`: `AiSidecarClient` (WP-1005) speaks the sidecar's HTTP job API (`submitJob`, `jobStatus`,
`jobResult`, `launchSidecar`), `loadStemBundle()` (WP-1003) reads the `stems.json` the splitter writes, and
`addStemTracks()` (WP-1004) turns a bundle into sample tracks on their own mixer channels. What is missing is the
thing that ties them together the way a GUI needs it: one object that takes an audio file, submits the job, keeps
checking on it, reports progress, and puts the stems into the song when they arrive - while the GUI thread stays
free. That object is this package; a later package puts the job panel and the right-click action on top of it, so
everything here is a `QObject` with signals and no widget.

Existing code this package reuses (read it first, do not reimplement it): `include/AiSidecarClient.h` - call
`submitJob()` and `jobStatus()` exactly as they are declared, with their defaults, and let them report their own
error strings; `include/StemBundle.h` (`loadStemBundle`, which already sorts the stems by name and already rejects a
bundle it does not like); `include/StemImport.h` (`addStemTracks`, which appends and already leaves existing tracks
and channels alone); the fake-sidecar set-up in `tests/src/core/AiSidecarClientTest.cpp` (`FakeSidecar`: a
`QTcpServer` on 127.0.0.1 that answers with the next canned response - your test uses the same idea); the
engine set-up of `tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in `initTestCase`,
`Engine::destroy()` in `cleanupTestCase`).

Sidecar protocol (from WP-1005, unchanged - invent nothing beyond it):
```
POST /jobs    body {"backend": <id>, "task": <id>, "params": {...}}   -> HTTP 202 {"job_id": <id>}
GET  /jobs/<job_id>                                                   -> HTTP 200 job snapshot
```
A job snapshot is a JSON object with `job_id`, `backend`, `task`, `state` (one of `queued`, `running`, `cancelling`,
`done`, `failed`, `cancelled`), `progress` (a number 0..1 or null) and, when it has them, `result` and `error` (an
object with `code` and `message`). The stem splitter writes `stems.json` next to its WAVs; this package fixes the
name the job's `result` object carries that file under: `stems_json`, a string with the path of the bundle file.
That key name and the `input` parameter name below are this package's contract with the sidecar - use exactly them.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
(The hidden check's scope rule allows exactly these 5 paths and `TASKS/WP-1011-*.md` - the task file with the
handoff filled is expected in the commit.)
- `include/StemSplitJob.h` (new) - the class below. Include guard `LMMS_STEM_SPLIT_JOB_H`, GPL header like
  `include/AiSidecarClient.h`, `Q_OBJECT` in the class, and the namespaces spelled as two nested blocks,
  `namespace lmms {` and `namespace ai {`, not `namespace lmms::ai`. Include `<QObject>`, `<QElapsedTimer>`,
  `<QString>`, `<QTimer>` and `"lmms_export.h"`; include no widget or dialog header (checked: `QWidget`,
  `QApplication`, `QMessageBox` and `MainWindow.h` do not appear in either new file).
- `src/core/StemSplitJob.cpp` (new) - the implementation.
- `src/core/CMakeLists.txt` - ONE added line `	core/StemSplitJob.cpp` at its sorted place (the list is sorted
  case-insensitively; on current `main` that is between `	core/StemImport.cpp` and
  `	core/TempoSyncKnobModel.cpp`). Add a line, change none, and add yours only once.
- `tests/src/core/StemSplitJobTest.cpp` (new) - QtTest class `StemSplitJobTest`,
  `QTEST_GUILESS_MAIN(StemSplitJobTest)`, the four slots named under Acceptance criteria below. Fixtures
  (stems.json + WAVs) are written into a `QTemporaryDir`, never fixed paths; the fake sidecar is a
  `QTcpServer` on 127.0.0.1 on a port the OS picked. Needs an engine, so `Engine::init(true)` /
  `Engine::destroy()`. No real sidecar, no real model, no network beyond 127.0.0.1.
- `tests/CMakeLists.txt` - ONE added line `	src/core/StemSplitJobTest.cpp` at its sorted place (on current
  `main` directly after `	src/core/StemResidualTest.cpp`). Add yours exactly once; the list stays sorted.

Pitfalls (verified, they cost time):
- A `QObject` class without `Q_OBJECT` compiles and only fails at the link step with
  `undefined reference to lmms::ai::StemSplitJob::failed(QString const&)` for every signal - `CMAKE_AUTOMOC` is on
  in `src/CMakeLists.txt` and `tests/CMakeLists.txt`, so the macro is all it needs.
- Raw string literals inside a QtTest class body break moc 5.15 here (the meta-object is not emitted and the test
  fails to link). Write the JSON fixtures as ordinary escaped C++ strings.
- Every request blocks inside `AiSidecarClient` while processing events, so a fake sidecar in the same thread works;
  and your test waits by processing events (`QCoreApplication::processEvents` in a loop with a deadline), never by
  sleeping.

### Interface (exact)
```cpp
namespace lmms {
namespace ai {

class LMMS_EXPORT StemSplitJob : public QObject
{
	Q_OBJECT
public:
	StemSplitJob(int port, const QString& audioFile, QObject* parent = nullptr);

	void setPollInterval(int milliseconds);
	int pollInterval() const;

	void setJobTimeout(int milliseconds);
	int jobTimeout() const;

	void start();
	bool running() const;

signals:
	void progress(int percent);
	void finished(int tracks);
	void failed(const QString& error);
};

} // namespace ai
} // namespace lmms
```
The private part is yours (the submit/poll slots or private functions, a `QTimer` each, an elapsed clock...). The
constructor stores the port and the path and changes nothing else: `pollInterval()` is `500`, `jobTimeout()` is
`300000`, `running()` is false, and no request is sent. Both timers are single shot.

### Behaviour (normative)
The job talks to a sidecar that is already running; this class never starts or stops one (`launchSidecar` is not
called). Everything runs on the thread that owns the object; the calls need an initialized engine (like
`addStemTracks`) and must never be made from an engine or realtime thread. The only waiting is inside
`AiSidecarClient`, one bounded request at a time: neither new file mentions `QThread`, `sleep`, `msleep` or
`waitFor` anywhere, including in comments.

What is checked in the source, in BOTH new files (`include/StemSplitJob.h` and `src/core/StemSplitJob.cpp`):
`jobResult(`, `launchSidecar(` and `QProcess` do not appear **outside comments** - the check reads the files with
their comments removed, so a comment saying why `jobResult()` is not called is fine, the code may not name it. (The
`QThread` / `sleep` / `msleep` / `waitFor` ban above is the one that also covers comments.)

1. `start()` - if `start()` was already called once (the job is still running, or already over however it ended),
   do nothing at all (no second submit, and the clock is not restarted). Otherwise the job is running from now on, its own clock starts here, and a **0 ms single-shot
   timer** is armed: `start()` itself sends no request and waits for nothing - it returns with nothing sent. The
   clock of rule 4 runs from this call, not from the submit, and no deadline is checked before the submit: if no
   event loop runs for longer than the whole timeout, the submit still goes out, and the first poll after it ends
   the job with the timeout message (one request in all).
2. When that timer fires, submit: `submitJob(port, "demucs", "separate", params, &jobId, &error)` with the client's
   default timeout (`timeoutMs` is not passed). `params` is a JSON object with exactly ONE key, `input`, whose value
   is the audio file path **exactly as it was given to the constructor** - a relative path stays relative, nothing
   is cleaned, absolutized or resolved. So the body is
   `{"backend": "demucs", "task": "separate", "params": {"input": "<audio file path as given>"}}`.
   If `submitJob` returns false, the job is over: emit `failed(<the message submitJob set>)` unchanged (for a port
   outside `1..65535` that is `invalid sidecar port <port>`, e.g. `invalid sidecar port 0`; for a POST the sidecar
   answers HTTP 400 with `{"error": {"code": "bad_input", "message": "no such file"}}` it is
   `bad_input: no such file`) and no status request is ever sent.
3. Polling: after a successful submit, and after every status answer, re-arm the poll timer for the value
   `pollInterval()` has at that moment (both setters may be called while the job runs; a new interval counts from
   the next re-arm, a new timeout from the next poll) - so at least that long passes between two status requests. The value is
   really the timer's: after `setPollInterval(60000)` before `start()`, no second request can arrive within a
   second. Re-arm the timer only once the answer came back: do not arm it before sending the request and do not use
   a repeating timer, because the request itself keeps processing events while it waits - so while one status
   request is still waiting for its answer, no other request may be out (a sidecar answering 500 ms late sees
   exactly two requests, the submit and that one, when it answers). Each poll sends exactly ONE
   `jobStatus(port, <job id>, &status, &error)` (the client's default timeout again) and reads the snapshot itself:
   `jobResult()` is not used, because it would ask for the same snapshot a second time. The path of that request is
   the job id the submit answered, e.g. `GET /jobs/j7 HTTP/1.1`.
4. Before every status request - and only there - check the job's deadline: if the clock shows at least
   `jobTimeout()` milliseconds since `start()`, the job is over with
   `sidecar job timed out after <jobTimeout> ms` (`<jobTimeout>` the timeout in effect at that moment, e.g.
   `sidecar job timed out after 200 ms`; with a timeout of `0` the first poll fails that way, after the submit).
   The deadline is not looked at again once the request is out, and no timer of its own watches it: an answer that
   arrives after the deadline is handled by rules 5 to 7 as usual - a late `done` still adds its tracks and emits
   `finished()`, and a late `running` still emits its progress, then the NEXT poll times out.
5. If a status request fails, the job is over with `failed(<the message jobStatus set>)` unchanged - e.g. a sidecar
   that answers HTTP 500 with `{"error": {"code": "backend_down", "message": "demucs is not running"}}` gives
   `backend_down: demucs is not running`, and nothing listening gives
   `cannot reach http://127.0.0.1:<port>/jobs/j7`. No further request is sent.
6. What the snapshot decides, in THIS order, on its `state` string and nothing else:
   1. `"done"` - success. Take `result`: if it is not a JSON object, the job is over with
      `no result for job <job id>`. In that object take `stems_json`: if it is not a string, or an empty string, the
      job is over with `no stems.json for job <job id>`. Otherwise `loadStemBundle(<stems_json, as given>, &e)`: if
      it returns nothing, the job is over with `failed(<e>)` - the loader's message unchanged, e.g.
      `cannot read /tmp/x/stems.json`, `no stems` for a bundle whose `stems` list is empty, or
      `stem 'drums': missing file /tmp/x/drums.wav`. Otherwise `addStemTracks(<the bundle>, Engine::getSong())` and
      emit `finished(<what addStemTracks returned>)` - the stems arrive in the order `loadStemBundle` sorted them,
      on their own new mixer channels. The audio file that was split is never opened, read or written by this class,
      and everything already in the song - tracks, clips, mixer channels - stays exactly as it was.
   2. `"failed"` - over, with `job <job id> failed: <message>` when the snapshot's `error` is an object whose
      `message` is a string, and with `job <job id> failed` when it is not (no `error` at all, `error` a plain
      string, or a `message` that is not a string).
   3. `"cancelled"` - over, with `job <job id> cancelled`.
   4. anything else - `queued`, `running`, `cancelling`, an unknown state string, or no `state` at all: the job is
      still going; report its progress (below) and poll again.
   The `state` decides, not the presence of a `result`: a snapshot that carries a full `result` object but whose
   `state` is `running` does NOT finish the job, and a snapshot whose `state` is `failed` does not succeed even if it
   carries a `result` object.
7. `progress(int percent)`: emitted only for a snapshot that was not terminal (rule 6.4) and whose `progress` is a
   JSON number. The percent is that number times 100, **truncated toward zero**, then clamped into `0..100`: `0` ->
   `0`, `0.4` -> `40`, `0.999` -> `99`, `1` -> `100`, `1.5` -> `100`, `-0.5` -> `0`. A `progress` that is missing,
   `null` or not a number (e.g. `"50%"`) emits nothing. A terminal snapshot emits no `progress`, not even with
   `"progress": 1`.
8. One terminal signal per job. `finished()` or `failed()` is emitted exactly once, never both, and by then the job
   is over: `running()` is already false at the moment the signal is delivered, both timers are stopped, no further
   request is sent (not one), and a later `start()` does nothing. This holds for EVERY way a job can end, not just
   for success: a submit that failed (rule 2), a status request that failed (rule 5), any terminal snapshot of
   rule 6, and the timeout of rule 4 all leave `running()` false when `failed()` arrives, send nothing more, and a
   later `start()` adds no request and no second signal.

### Acceptance criteria
- [ ] `tests/src/core/StemSplitJobTest.cpp` has these four slots (exact names), each proving what its section says:
      `submit_posts_the_separate_job` (the POST body with `demucs` / `separate` / `input`, and that `start()` sent
      nothing yet when it returned), `progress_percent_from_the_snapshot` (the percents in order, and that a
      `null`/missing/non-number progress emits nothing), `failed_job_reports_the_sidecar_message` (a status request
      the sidecar rejected -> exactly its message, nothing added, no more requests),
      `tracks_are_added_and_nothing_existing_changes` (a done job adds the bundle's tracks - and the track and clip
      that were there before, and the split file itself, are unchanged). Paste the test run.
- [ ] Your test also shows a `stems_json` pointing at a bundle that cannot be read and at a bundle with an empty
      `stems` list: both end with `failed()` carrying `loadStemBundle`'s own message and add nothing. Paste them.
- [ ] `QT_QPA_PLATFORM=offscreen $B/tests/StemSplitJobTest` passes every slot (paste the output).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- No GUI: no widget, no dialog, no job panel, no right-click action, no `MainWindow`, no `src/gui/` file.
- Do not start, stop or restart the sidecar: `launchSidecar` is not called and no `QProcess` appears in the new
  files. The caller owns the sidecar and passes its port.
- No cancel, no retry, no resume, no job id kept across jobs, no `deleteLater`, no thread of any kind.
- Nothing except the 5 files above: no change to `AiSidecarClient`, `StemBundle`, `StemImport`, `Song`,
  `TrackContainer`, `main.cpp` (no CLI action) or any CMake file other than the two lines above. No new dependency.
- No residual / original-mix track, no tempo change, no saving, no `<aidata>`, no provenance: adding tracks to the
  open song is all this does.

## Git
- Branch `wp-1011-stemsplitjob-split-one-audio` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1011: StemSplitJob - split one audio file into stem tracks without blocking the GUI`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1011-stemsplitjob-split-one-audio.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### Files (exactly the 5 + this task file)
`include/StemSplitJob.h`, `src/core/StemSplitJob.cpp` (new), `src/core/CMakeLists.txt` (one added line
`core/StemSplitJob.cpp` between `core/StemImport.cpp` and `core/TempoSyncKnobModel.cpp`, no line changed),
`tests/src/core/StemSplitJobTest.cpp` (new), `tests/CMakeLists.txt` (one added line
`src/core/StemSplitJobTest.cpp` directly after `src/core/StemResidualTest.cpp`). Nothing else in the tree changed;
`build/` is git-ignored.

Scope and forbidden-token self-check (both new source files):

```
$ for f in include/StemSplitJob.h src/core/StemSplitJob.cpp; do
    echo "== $f"
    grep -c -E "QThread|sleep|msleep|waitFor" "$f"                       # anywhere, comments included
    grep -c -E "jobResult\(|launchSidecar\(|QProcess" "$f"               # code (also absent from comments)
    grep -c -E "QWidget|QApplication|QMessageBox|MainWindow\.h" "$f"
  done
== include/StemSplitJob.h
0
0
0
== src/core/StemSplitJob.cpp
0
0
0
$ grep -c StemSplitJob src/core/CMakeLists.txt tests/CMakeLists.txt
src/core/CMakeLists.txt:1
tests/CMakeLists.txt:1
```

### Build warning-free, whole unit-test suite (`lz_build.sh "$PWD" --test`)
Cold run (fresh `--out` dir) and the reuse run of the final tree, both warning-free; ctest output below is the
final tree:

```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/lzb.WbPReq" | tail -1
<worktree>/build/lzb.WbPReq
$ grep -c "warning:" "$B/lz_build.log"
0

$ cd "$B/tests" && ctest --output-on-failure -j 8
 1/22 Test  #9: ControlCatalogTest ...............   Passed    0.56 sec
 2/22 Test #16: SongLoadTest .....................   Passed    0.57 sec
 3/22 Test  #2: AiJobRecordsTest .................   Passed    0.59 sec
 4/22 Test #19: StemResidualTest .................   Passed    0.60 sec
 5/22 Test  #7: AudioEngineTeardownTest ..........   Passed    0.63 sec
 6/22 Test  #1: AiDataTest .......................   Passed    0.63 sec
 7/22 Test #21: TimelineTest .....................   Passed    0.54 sec
 8/22 Test  #5: AudioAnalysisTest ................   Passed    0.57 sec
 9/22 Test  #8: AutomatableModelTest .............   Passed    0.56 sec
10/22 Test #22: AutomationTrackTest ..............   Passed    0.57 sec
11/22 Test #17: StemBundleTest ...................   Passed    0.03 sec
12/22 Test  #4: ArrayVectorTest ..................   Passed    0.03 sec
13/22 Test  #6: AudioBufferTest ..................   Passed    0.03 sec
14/22 Test #13: ProjectVersionTest ...............   Passed    0.03 sec
15/22 Test #11: MathTest .........................   Passed    0.03 sec
16/22 Test #14: RelativePathsTest ................   Passed    0.03 sec
17/22 Test #10: Loudness1770Test .................   Passed    0.13 sec
18/22 Test #12: ProjectSummaryTest ...............   Passed    0.72 sec
19/22 Test #15: SampleTrackExportTest ............   Passed    0.74 sec
20/22 Test #18: StemImportTest ...................   Passed    0.52 sec
21/22 Test #20: StemSplitJobTest .................   Passed    7.37 sec
22/22 Test #3: AiSidecarClientTest ..............   Passed   16.10 sec
100% tests passed, 0 tests failed out of 22
Total Test time (real) =  16.11 sec
```

### `QT_QPA_PLATFORM=offscreen $B/tests/StemSplitJobTest`
```
********* Start testing of StemSplitJobTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : StemSplitJobTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : StemSplitJobTest::initTestCase()
PASS   : StemSplitJobTest::submit_posts_the_separate_job()
PASS   : StemSplitJobTest::progress_percent_from_the_snapshot()
PASS   : StemSplitJobTest::failed_job_reports_the_sidecar_message()
PASS   : StemSplitJobTest::tracks_are_added_and_nothing_existing_changes()
PASS   : StemSplitJobTest::stems_json_that_cannot_be_read_adds_nothing()
PASS   : StemSplitJobTest::empty_stem_list_adds_nothing()
PASS   : StemSplitJobTest::one_request_at_a_time_and_a_late_answer_still_counts()
PASS   : StemSplitJobTest::poll_interval_is_the_timer_of_the_next_re_arm()
PASS   : StemSplitJobTest::job_deadline_ends_the_job_before_the_next_request()
PASS   : StemSplitJobTest::start_without_an_event_loop_still_submits_once()
PASS   : StemSplitJobTest::cleanupTestCase()
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 7283ms
********* Finished testing of StemSplitJobTest *********
```
Re-run three more times (the timing slots must not be flaky):
```
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 7227ms
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 7215ms
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 7198ms
```

### The four required slots and what each one pins down
- `submit_posts_the_separate_job` - after `start()` returns, `requestCount() == 0` and `running()` is true, so
  `start()` sent nothing; the recorded `POST /jobs` body has exactly the keys `backend`/`task`/`params` with
  `demucs`, `separate` and a `params` that is exactly `{"input": "./sub dir/../song.wav"}` - the path reaching the
  sidecar untouched, `.`/`..` and space included; the poll is `GET /jobs/j7 HTTP/1.1`, i.e. the job id the submit
  answered; the terminal snapshot leaves `running()` false with exactly one `failed()`; a second `start()` adds no
  request and no second signal; and a submit that fails (port 0) ends with `invalid sidecar port 0` while the
  sidecar saw nothing at all.
- `progress_percent_from_the_snapshot` - 12 snapshots, one status request each (`requestCount() == 13`). The percents
  arrive in exactly this order: `0, 40, 99, 100, 0, 25, 75, 75` - from `0`, `0.4`, `0.999`, `1.5` (clamped), `-0.5`
  (clamped to 0), `cancelling 0.25`, no-`state` `0.75`, unknown state `working 0.75`. `null`, missing and `"50%"`
  progress emit nothing; a snapshot with a full `result` object but `state: running` does not finish the job (the
  run continued to the cancelled snapshot, which is what ended it, and its `progress: 1` emitted nothing).
- `failed_job_reports_the_sidecar_message` - an HTTP 500 status answer gives exactly
  `backend_down: demucs is not running`, nothing is added to the song, and 400 ms of further event processing shows
  `requestCount()` still 2 (nothing asked again; the poll interval is 50 ms, so a poll that kept going would show
  up). Then five terminal snapshots, each with one later `start()` that changes nothing:
  `job j7 failed: model not downloaded` (error object with a message), `job j7 failed` for `error` a plain string,
  for a `message` that is not a string, and for a `failed` snapshot that carries a full `result` object (the state
  decides, not the result), and `job j7 cancelled`. Finally the sidecar stops listening after the submit and the poll
  reports `cannot reach http://127.0.0.1:<port>/jobs/j7`.
- `tracks_are_added_and_nothing_existing_changes` - a `done` job whose `result.stems_json` names a real bundle in a
  `QTemporaryDir` emits `finished(2)` with no `failed()` and no `progress()`; the two new sample tracks are named
  `bass`, `drums` - the order `loadStemBundle()` sorted them, not the order the bundle listed them - each with one
  clip at position 0 holding its own WAV and its own new mixer channel at `channelsBefore + i` named after it.
  The `SampleTrack` + `SampleClip` that were added before the job still have their name, their one clip, the same
  sample file and position 0; `numChannels()` went up by exactly 2; and the split file `song.wav` (as well as
  `stems.json`) is byte-for-byte the same afterwards - the class never opens it.

### `stems_json` that cannot be read, and an empty stems list (second acceptance criterion)
`stems_json_that_cannot_be_read_adds_nothing` and `empty_stem_list_adds_nothing` assert, for each case, exactly one
`failed()`, no `finished()`, `requestCount() == 2` (no third request) and unchanged track and channel counts:

| snapshot's `result` | `failed()` message |
| --- | --- |
| `stems_json: "/no/such/dir/stems.json"` | `cannot read /no/such/dir/stems.json` |
| `stems_json: "<tmpdir>/stems.json"`, bundle names a `drums.wav` that is not there | `stem 'drums': missing file <tmpdir>/drums.wav` |
| `stems: []` in an otherwise valid bundle | `no stems` |
| no `result` at all | `no result for job j7` |
| `"result": "stems.json"` (not an object) | `no result for job j7` |
| `result` object without `stems_json` | `no stems.json for job j7` |
| `stems_json: ""` | `no stems.json for job j7` |
| `stems_json: 7` (not a string) | `no stems.json for job j7` |

Every one of those is the loader's (or the protocol's) own message, unchanged.

### Extra slots covering the rest of the normative behaviour
- `one_request_at_a_time_and_a_late_answer_still_counts` - the fake holds the status request open for 300 ms; it saw
  exactly 2 requests (submit + that one), so nothing was in flight twice. The answer arrived after the 100 ms
  deadline and was still handled: `progress(40)` was emitted, and only the next poll ended the job with
  `sidecar job timed out after 100 ms` - without sending anything.
- `poll_interval_is_the_timer_of_the_next_re_arm` - `setPollInterval(60000)` before `start()`: after 600 ms of event
  processing only the submit had arrived. `setPollInterval(60000)` while the job runs, with 200 ms polls: the status
  request that was already armed with 200 ms still goes out, and the one after it does not - the new value is the
  next re-arm's.
- `job_deadline_ends_the_job_before_the_next_request` - timeout 0: exactly one request (the submit) and
  `sidecar job timed out after 0 ms`; timeout 200 with 50 ms polls: `sidecar job timed out after 200 ms` and the
  count stops dead there (the deadline check sent nothing); `setJobTimeout(0)` while the job runs ends it at the
  next poll with the message naming the timeout in effect then.
- `start_without_an_event_loop_still_submits_once` - 300 ms of wall clock with the event queue untouched sends
  nothing; when events are finally processed the submit still goes out (no deadline is checked before it) and the
  first poll after it ends the job - one request in all, `sidecar job timed out after 50 ms`.

### Notes for the reviewer
- Rule 6.1 read literally: `result` not being a JSON object is `no result for job <id>`, so `"result": "stems.json"`
  gives that and not `no stems.json ...`; the test first asserted the latter and the implementation was left alone.
- The clock is started in `start()` and only `poll()` looks at it - there is no timeout timer, matching "the deadline
  is not looked at again once the request is out".
- `jobResult()` is deliberately never named in either new file (the comment in `poll()` explains why in other words),
  and `launchSidecar()`/`QProcess` appear nowhere: the caller owns the sidecar.
- No `PROPOSE:` notes - nothing outside the 5 files needed to change.
