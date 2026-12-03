---
id: WP-1044
title: TranscribeJob - survive being destroyed while the job is waiting for the sidecar
phase: B
status: ready
depends_on: [WP-1005, WP-1032, WP-1043]
estimate_agent_hours: 1
human_review: none
touches: [src/core/TranscribeJob.cpp, tests/src/core/TranscribeJobTest.cpp]
---

## Context - why this exists

`TranscribeJob` (WP-1032, WP-1043) drives the sidecar through `AiSidecarClient` (WP-1005). Both calls it
makes, `submitJob()` and `jobStatus()`, are **synchronous**: inside `requestJsonObject()` in
`src/core/AiSidecarClient.cpp` the client arms a `QTimer`, waits with a nested `QEventLoop` (`loop.exec()`,
line 117) and returns the answer. That nested loop keeps processing events - posted deletions among them. So
the whole `submit()` / `poll()` body runs with an event loop open underneath it, and anything that happens in
that window can destroy the job object *while its own member function is still on the stack*:

* the user clicks **Cancel** in a job panel, and the panel's slot deletes the job,
* the clip / project window / `Song` that started the job goes away,
* a `deleteLater()` posted from any of those slots - a deferred delete posted **inside** the nested loop is
  executed **by that same loop**, so the object is gone before `submitJob()` returns, and
* a slot connected to the job's own `progress()` signal deletes the job, and `poll()` then keeps going.

That is not hypothetical. Measured on `main` at `9a9ce72ffde6`, the base of this task: a probe that lets a
`delete` land 150 ms into a submit whose answer is held for 500 ms dies with **signal 11**, and the same for a
`deleteLater()` forced through that loop; 9 of the 11 "job destroyed mid-request" probes of that probe die that
way on their own. `m_jobId`, `m_pollTimer`, `m_clock`, `m_running`, `addNoteTrack()` and the `emit`s all touch
freed memory - the same job's own unit test, run against that code with the three slots of section 5 added,
dies with `malloc(): unsorted double linked list corrupted` (exit 134).

This is WP-1025 (`StemSplitJob`) applied to `TranscribeJob`, verbatim: a `QPointer` guard taken before each
blocking call, the job id received in a local, a self check after each way the call comes back and after the
synchronous `progress()` signal. Nothing else.

Do **not** touch the header, the client, the timers or the protocol: `include/TranscribeJob.h` stays
byte-identical - the guard is a local, not a member. This package depends on nothing that is not already on
`main`, and it must land before any GUI drives the job (WP-1033): a Cancel button, a closed window or a
deleted clip is exactly the "something destroyed the job from inside the wait" case.

Existing code to read first (reuse, do not reimplement): `src/core/TranscribeJob.cpp` itself (`submit()`,
`poll()`, `finishWith()`, `failWith()`), `src/core/AiSidecarClient.cpp` (where the nested loop lives - you are
not changing it), and the `FakeSidecar`, `pumpEventsFor`, `writeFile`, `midiFileOf`, `threeNoteEvents`,
`threeChannelNoteEvents` and
`doneSnapshot` helpers already in `tests/src/core/TranscribeJobTest.cpp` - your new slots use exactly those,
no new fixture. (`FakeSidecar::Response` has a `delayMs` field already, which is what lets a test hold an
answer back; the `Response` struct and `enqueue()` are quoted in section 5.)

## Spec - normative (this task file is the contract)

### Files (these 2 source files, plus the task file; stage no others)
The hidden check's scope rule allows exactly `src/core/TranscribeJob.cpp` and
`tests/src/core/TranscribeJobTest.cpp` (plus the task file). `include/TranscribeJob.h`,
`include/AiSidecarClient.h`, `src/core/AiSidecarClient.cpp`, `include/NoteImport.h`,
`src/core/NoteImport.h`, `include/MidiFileReader.h`, `src/core/MidiFileReader.h`,
`src/core/CMakeLists.txt` and `tests/CMakeLists.txt` must be **unchanged**. The test file may only grow - the
check rejects a single deleted or modified line in it, so **append new slots, keep every existing slot as it
is.**

### 1. The guard: a `QPointer` of `this`, checked after every blocking call
Add `#include <QPointer>` to `src/core/TranscribeJob.cpp`. In `submit()` and in `poll()`, **before** the
blocking client call, take a guard of this object:

```cpp
const QPointer<TranscribeJob> self = this;
```

A `QPointer` is reset to null by `QObject`'s destructor, so `self.isNull()` afterwards says whether this object
is still alive. `self` is a local `const QPointer<TranscribeJob>` - do not add a member, do not use `this`
pointers, flags or `deleteLater()` tricks instead, and take it **before** the call, never after it: a guard
built from an object that is already gone is no guard. The check counts them: the file must contain
`QPointer<TranscribeJob>` exactly twice, once in each of the two functions.

### 2. `submit()`: the job id never arrives through the member
`submit()` already receives the id into a local and writes the member only afterwards - keep it exactly that
way, because `submitJob()` in `src/core/AiSidecarClient.cpp` does `*jobId = id.toString();` **after** its own
wait: a job destroyed during that wait would be written into freed memory. So `&m_jobId` must not appear
anywhere in `src/core/TranscribeJob.cpp` (the check greps the whole file, comments blanked - so do not name it
in a comment either):

```cpp
QString jobId;
if (!submitJob(m_port, "basicpitch", "transcribe", params, &jobId, &error))
{
        if (self.isNull()) { return; }      // gone: no message, no signal
        failWith(error);
        return;
}
if (self.isNull()) { return; }              // gone: no id stored, no poll timer armed
m_jobId = jobId;
m_pollTimer.start(m_pollIntervalMs);
```

`submitJob()` comes back in two different ways, so it needs **two `if (self.isNull())` of its own**, one per
way - one inside the error branch and one after it:

* **in the error branch**: an `if (self.isNull()) { return; }` strictly between the `submitJob(` line and the
  `failWith(error);` line - a refused submit must not report a failure through a job that is gone;
* **on the success path**: a second `if (self.isNull()) { return; }` strictly between that `failWith(` line and
  the `m_jobId = jobId;` line.

Both are required and neither can stand in for the other: the error branch ends in a `return`, so a single check
after the branch never runs when the submit was refused, and a single check inside the branch never runs when it
succeeded. `m_jobId = jobId;` and the re-arm `m_pollTimer.start(m_pollIntervalMs);` must both come after the
second check. The acceptance probes read those positions, not just the presence of a check. They look at the
code only: comments are blanked first, so write any comment you like on or around a guard.

### 3. `poll()`: the answer is dropped, and nothing is re-armed, when the job is gone
Same shape around `jobStatus(m_port, m_jobId, &status, &error)` - and, as in `submit()`, that call needs **two
`if (self.isNull())` of its own**, one per way it comes back, plus the one after the progress signal:

* **in the error branch**: an `if (self.isNull()) { return; }` strictly between the `jobStatus(` line and the
  `failWith(error);` line - a status request that was refused (an HTTP status other than 200) or whose
  connection died must not report a failure through a job that is gone: no `failWith()`, so no `failed()` and
  no message;
* **on the success path**: a second `if (self.isNull()) { return; }` strictly between that `failWith(` line and
  the first line that looks at the answer, `const QString state = status.value("state").toString();` - the
  snapshot is dropped whole: **no `readMidiNotes()`, no note track, no mixer channel, no `finished()`, no
  `failed()`, no `progress()`**;
* after the synchronous `emit progress(percentOf(progressValue.toDouble()));`, a third `if (self.isNull())`
  before re-arming: a slot of that very signal may have destroyed the job. The `isNull()` check must come
  strictly between the `emit progress(` line and the `m_pollTimer.start(` re-arm.

Again the two guards around `jobStatus()` are separate checks, and the acceptance probes read those positions:
the error branch ends in a `return`, so one check placed after the branch is no guard at all for a refused
request, and one placed inside it is no guard for a request that was answered.

`poll()` may keep passing the member itself - `jobStatus(m_port, m_jobId, &status, &error)` is not the hazard
`&m_jobId` is: `jobStatus()` in `src/core/AiSidecarClient.cpp` reads its `jobId` argument exactly once, in
`const QString path = QStringLiteral("/jobs/") + jobId;` (line 277), before it sends anything, and after its
wait it uses only `path` and `url`, which are its own locals. Nothing of the job is read inside the wait there.
`submitJob()` is the opposite case - it writes through the pointer it is given, *after* its wait - which is why
section 2 forbids `&m_jobId` and this section leaves the call alone.

A slot of `finished()` or `failed()` may destroy the job too: after either `emit` nothing of the object may be
touched any more, neither in `finishWith()` / `failWith()` after their `emit` nor in `submit()` / `poll()` after
calling them. (That is how the code is written today - keep it so: no statement after those emits, and a plain
`return` after the calls.)

Nothing of the object may be touched between a blocking call and its check - no member read, no `emit`, no
timer call. Keep the deadline check where it is (before the request), keep the state handling, the strings and
the percent arithmetic exactly as they are.

### 4. What stays exactly as it is
Signals, their order and their payload (`progress(int)`, `finished(int tracks)`, `failed(QString)`), all
message strings (`job %1 failed: %2`, `job %1 failed`, `no result for job %1`, `no MIDI file for job %1`,
`artifacts.midi must be an absolute path: %1`, `job %1 cancelled`, `sidecar job timed out after %1 ms`), the
fallback track name `transcription`, the order of the `done` branch (read the MIDI file, then the empty-list
short circuit, then the name, then `addNoteTrack()`, then `finishWith()`), the request count (one `POST /jobs`,
then one `GET /jobs/<id>` per poll, one at a time), the timeout behaviour, `start()`'s one-job-per-object rule,
`running()`, the `audio_path` / `basicpitch` / `transcribe` names: **unchanged**. A job that is *not* destroyed
must behave exactly as before - the hidden check pins the messages and the request counts of a live job. A
guard must never change what a live job does; it only stops the code that would touch a dead one.

### 5. `tests/src/core/TranscribeJobTest.cpp` - append exactly these three slots
Add three new test slots to the existing `TranscribeJobTest`, named **verbatim** as follows (the check greps
for these names). Use the `FakeSidecar` already in that file: it can already hold an answer back, and no
fixture line may change.

```cpp
struct Response
{
	int status = 200;
	QByteArray body;
	bool answer = true; // false: accept the connection, never answer
	int delayMs = 0; // answer only this late, keeping the request open
};
void enqueue(const Response& response) { m_responses.enqueue(response); }
```

So `fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 500});` records the request at once and writes the answer
500 ms later: the job is provably still inside the client's nested event loop when the delete is armed (the
reference arms it with a 150 ms `QTimer::singleShot`). `requestCount()` is how many requests arrived.

* `the_job_destroyed_during_the_submit_wait_sends_nothing_more()` - the submit answer is held; the job is
  destroyed while the request is out (once with a direct `delete`, once with `deleteLater()` forced through
  `QCoreApplication::sendPostedEvents(job, QEvent::DeferredDelete)`); afterwards the sidecar saw the `POST` and
  nothing else - no `GET /jobs/...` - the song still has the tracks and mixer channels it had before, and none
  of `progress()`, `finished()`, `failed()` arrived.
* `the_job_destroyed_during_a_status_wait_adds_no_track()` - the job is destroyed while a status request is
  held open whose answer is a **real** `done` snapshot: `doneSnapshot(midiFile)` over a real one-track `.mid`
  written with `midiFileOf(threeNoteEvents())` (three notes, so `addNoteTrack()` really would add a track). No
  track, no mixer channel, no signal.
* `a_slot_of_progress_may_destroy_the_job()` - a lambda connected to `TranscribeJob::progress` deletes the
  job; the job must not crash, must not add a track, must not emit `finished()` or `failed()`, and must not
  keep polling.

Each of the three asserts on all three things: `fake.requestCount()`, the song's `tracks()` (and its mixer
channels), and the signal counts.

Drive the destruction with something that runs inside the nested loop (`QTimer::singleShot(150, ...)` armed
before the blocking call is what the reference uses) - never delete from the test body itself, that is not the
bug. After the job is gone your slot must not use the `job` pointer again either: assert on
`fake.requestCount()`, on the song, on signal spies - never on the destroyed job. A `QSignalSpy` attached
**before** the delete is fine and stops recording when the sender dies (measured on this Qt 5.15.13);
`TranscribeJobTest` is run twice, the second time with `MALLOC_PERTURB_=165`, which fills freed memory with
`0x5a` - a slot that reads the job back after destroying it and only looks fine because the block still held
its old bytes fails there (acceptance 16).

## Acceptance criteria (what the hidden check asserts, one line each)
1. `scope_only_allowed_files` - only the two files above changed; `submodules_untouched`.
2. `scope_out_of_scope_paths_untouched` - header, client, note/MIDI import files, both `CMakeLists.txt`
   unchanged.
3. `additive` on `tests/src/core/TranscribeJobTest.cpp` - no line deleted from the test file.
4. `uses_qpointer_of_the_job` - `QPointer<TranscribeJob>` appears in `src/core/TranscribeJob.cpp`.
5. `includes_qpointer` - `#include <QPointer>` appears in it.
6. `no_job_id_written_through_the_member` - `&m_jobId` does not appear in it at all.
7. `guard_is_a_local_taken_once_per_function` - `QPointer<TranscribeJob>` appears exactly twice in it: one
   local in `submit()`, one in `poll()`.
8. `change_stays_small` - at least 5 and at most 80 added lines, and at most 12 deleted lines, in
   `src/core/TranscribeJob.cpp` (a real guard is a handful of lines; a rewrite is not this task).
9. `submit_guard_is_taken_before_the_blocking_call` - in `submit()`, the `QPointer<TranscribeJob>` line comes
   before the `submitJob(` line.
10. `poll_guard_is_taken_before_the_blocking_call` - in `poll()`, the `QPointer<TranscribeJob>` line comes
    before the `jobStatus(` line.
11. `submit_job_id_is_stored_only_after_a_self_check` - in `submit()`, an `isNull()` check after the
    `submitJob(` call and before the write to `m_jobId`.
12. `poll_re_arms_only_after_a_self_check` - in `poll()`, an `isNull()` check between `emit progress(` and the
    `m_pollTimer.start(` re-arm.
13. `submit_error_branch_has_its_own_self_check` - in `submit()`, an `isNull()` strictly between the
    `submitJob(` line and the next `failWith(` line.
14. `submit_success_path_has_its_own_self_check` - in `submit()`, another `isNull()` strictly between that
    `failWith(` line and `m_jobId = jobId;`.
15. `poll_error_branch_has_its_own_self_check` - in `poll()`, an `isNull()` strictly between the `jobStatus(`
    line and the next `failWith(` line.
16. `poll_success_path_has_its_own_self_check` - in `poll()`, another `isNull()` strictly between that
    `failWith(` line and the first line that uses the answer,
    `const QString state = status.value("state").toString();`.
17. `test_has_the_three_new_slots` - the three slot names from section 5 are in the test file;
    `new_slots_destroy_and_assert` - each of the three bodies contains a `delete` or `deleteLater` and looks at
    `requestCount()`, at the `tracks` and at signal `count()`s. `new_slots_fail_on_the_unfixed_job` -
    `TranscribeJobTest` with your slots, built against the **unfixed** `TranscribeJob.cpp` of the base and run
    with `MALLOC_PERTURB_=165`, fails or crashes (the file as a whole; not every slot has to).
18. `build_ok`, `build_warning_free`, `unit_tests_pass`, `TranscribeJobTest_pass`, `demo_render_ok` - the
    standard gates: no new compiler warning, every unit test in `tests/CMakeLists.txt` green.
19. `new_slots_green_with_poisoned_heap` - `TranscribeJobTest` is run a second time started with
    `MALLOC_PERTURB_=165`, which fills freed memory with `0x5a`: every slot of that file, the ones already
    there plus your 3, must still pass. A slot that destroys the job must not touch the job pointer afterwards
    - in the test just as in the job - because reading freed memory back as it was is not proof that nothing
    was read.
20-32. thirteen hidden probe slots against a fake sidecar, each destroying the job at one point: during the
    submit wait (direct `delete`, and `deleteLater()`), during a refused submit, during a status request
    answered `running` / `done` with a real MIDI file of three notes / `failed` / refused with HTTP 500 (an
    `error` body, so `jobStatus()` really comes back false) / with the connection dropped, from a slot of
    `progress()`, of `finished()` and of `failed()`, plus two probes that a live job still reports the same
    messages (`job j7 failed: gpu busy`, `no result for job j7`,
    `artifacts.midi must be an absolute path: out/midi/song.mid`) and the same request counts (4 requests,
    `finished(1)`, 2 `progress`, one new track and one new mixer channel). For every destroyed case: no crash,
    no further request, no signal, no track and no mixer channel added. The thirteen run as one binary; the two
    live-job guards are its first slots so a crash later cannot hide them, and it runs with
    `MALLOC_PERTURB_=165`, which fills freed memory with `0x5a` - touching a destroyed job reads garbage
    instead of the object's own old bytes.

## Out of scope
* `include/TranscribeJob.h`, `AiSidecarClient` (both the header and the `.cpp`), `addNoteTrack()`,
  `readMidiNotes()`, the timers, the protocol, the state machine, the strings, the timeout rule - all
  unchanged.
* Cancelling a job, a cancel button, the job panel, WP-1033's GUI, `launchSidecar()`: nothing here.
* Making the client asynchronous, threads, a `QFuture`, or moving the work out of the GUI thread.
* General lifetime management of the job by whoever owns it (parents, `QObject` ownership, smart pointers in
  the panel): this package only makes the job safe *after* someone destroys it.
* Other lifetime hazards outside `submit()` and `poll()` (`start()`, `setPollInterval()`, `setJobTimeout()`,
  the setters).
* Anything about the notes, the track name, the tempo or the MIDI file besides "a destroyed job never gets
  that far": those are WP-1043's rules and are already probed there.

## Git
* Branch: `wp-1044-transcribejob-survive-being-destroyed`, created from the current HEAD (the integration base: do not switch to main first) at `9a9ce72ffde6`.
* One commit, message `WP-1044: TranscribeJob - stop at once when the job is destroyed mid-request` (the repo's
  `WP-XXXX: imperative summary` style).
* Stage explicit paths only (never `git add -A`): the two source files above **plus this task file** (the
  `TASKS/WP-1044-*.md` you are reading, with the handoff report filled in). Those three paths and nothing
  else - the scope rule rejects any other. The task file really is part of the commit.
* Do not push, do not merge, do not open a PR.

## Handoff report - completed by the agent

### What changed - the two allowed files and nothing else

`git status` before the commit, and the line counts:

```
$ git status --short
 M src/core/TranscribeJob.cpp
 M tests/src/core/TranscribeJobTest.cpp
?? TASKS/WP-1044-transcribejob-survive-being-destroyed.md
$ git diff --numstat
36	0	src/core/TranscribeJob.cpp
214	0	tests/src/core/TranscribeJobTest.cpp
```

Only those two source files are modified - `include/TranscribeJob.h`, `include/AiSidecarClient.h`,
`src/core/AiSidecarClient.cpp`, `include/NoteImport.h`, `src/core/NoteImport.h`,
`include/MidiFileReader.h`, `src/core/MidiFileReader.h`, `src/core/CMakeLists.txt`,
`tests/CMakeLists.txt` and the submodule directories are byte-identical to the base (`git status`
lists nothing else, and `git diff` on the whole tree touches only the two paths above).

`src/core/TranscribeJob.cpp` (+36 / **-0**, inside the 5..80 added / <=12 deleted window):

* `#include <QPointer>` after `<QJsonValue>`.
* `submit()`: a local `const QPointer<TranscribeJob> self = this;` taken before `submitJob(`; the id
  still comes back through the local `QString jobId` and reaches the member only after the
  success-path guard, so nothing is ever written through the member - `grep -n "&m_jobId" ->` no
  match anywhere in the file, comments included.
* `poll()`: the same local guard, taken before `jobStatus(`. `QPointer<TranscribeJob>` occurs exactly
  twice in the file, once per function (`grep -c -> 2`).
* Five guards, at exactly the positions sections 2 and 3 ask for. In the file as committed:

  ```
  146:	const QPointer<TranscribeJob> self = this;
  147:	if (!submitJob(m_port, "basicpitch", "transcribe", params, &jobId, &error))
  149:		if (self.isNull())                       // error branch, its own check
  153:		failWith(error);
  156:	if (self.isNull())                       // success path, its own check
  160:	m_jobId = jobId;
  164:	m_pollTimer.start(m_pollIntervalMs);

  186:	const QPointer<TranscribeJob> self = this;
  187:	if (!jobStatus(m_port, m_jobId, &status, &error))
  189:		if (self.isNull())                       // error branch, its own check
  193:		failWith(error);
  196:	if (self.isNull())                       // success path: the snapshot is dropped whole
  202:	const QString state = status.value("state").toString();

  307:		emit progress(percentOf(progressValue.toDouble()));
  310:		if (self.isNull())                       // a slot of progress() may have deleted it
  319:	m_pollTimer.start(m_pollIntervalMs);         // re-arm, after the check
  ```

  Nothing of the object is touched between a blocking call and its check; the deadline check stays
  where it was (before the request); nothing was added after the `emit` in `finishWith()` /
  `failWith()` or after a call to them (each is followed by a plain `return`).
* Signals and their order, every message string, the `transcription` fallback name, the order of the
  `done` branch, the one-request-at-a-time rule, the timeout rule, `start()`'s one-job-per-object
  rule, `running()`, `audio_path` / `basicpitch` / `transcribe`: untouched.

`tests/src/core/TranscribeJobTest.cpp` (+214 / **-0**, purely additive - no existing line changed or
deleted, the file only grew): the three slots named verbatim in section 5, appended after the last
existing slot, using only the fixture that was already there (`FakeSidecar` with its `delayMs`,
`pumpEventsFor`, `writeFile`, `midiFileOf`, `threeNoteEvents`, `doneSnapshot`, `snapshotSong`) and no
new helper or fixture line:

* `the_job_destroyed_during_the_submit_wait_sends_nothing_more()` - submit answer held with
  `delayMs = 500`, `delete` from a `QTimer::singleShot(150, ...)` armed after `start()`, then the
  same case with `job->deleteLater();` forced through
  `QCoreApplication::sendPostedEvents(job, QEvent::DeferredDelete)` inside that same nested loop.
* `the_job_destroyed_during_a_status_wait_adds_no_track()` - the status answer is a real `done`
  snapshot (`doneSnapshot(midiFile)`) over a real one-track `.mid` written with
  `midiFileOf(threeNoteEvents())` (three notes, so the import really would add a track), held open
  500 ms; the job is destroyed 150 ms into that wait.
* `a_slot_of_progress_may_destroy_the_job()` - a lambda connected to `TranscribeJob::progress`
  deletes the job from inside the emit.

Every slot drives the destruction from inside the nested loop, never from the test body, sets
`job = nullptr` afterwards and never uses the pointer again; the assertions are on
`fake.requestCount()` and the recorded request lines, on `song->tracks()` (identity, clip counts) and
`Engine::mixer()->numChannels()` plus the existing channels' names and volumes, and on the
`progress`/`finished`/`failed` spy counts.

### Acceptance evidence (real output)

Build + whole unit-test suite (`export QT_QPA_PLATFORM=offscreen` for the runs; `lz_build.sh --test`
also runs ctest and writes `$B/lz_build.log`):

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<worktree>/build/lzb.K6H8DD
$ grep -E "tests passed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 38
$ grep -i "warning" "$B/lz_build.log" | grep -i "\.cpp:\|\.h:"      # compiler warnings: none
$ grep -in "warning:" "$B/lz_build.log"
395:Warning: dropping duplicate messages in '<worktree>/data/locale/bs.qm':
613:Warning: dropping duplicate messages in '<worktree>/data/locale/sr.qm':
```

The only two `Warning:` lines in the whole log are the pre-existing `lrelease` locale notices above,
present identically on the base; no compiler warning was produced by this change.

`TranscribeJobTest` - the 17 slots that were there plus the 3 new ones:

```
$ "$B/tests/TranscribeJobTest"
PASS   : TranscribeJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more()
PASS   : TranscribeJobTest::the_job_destroyed_during_a_status_wait_adds_no_track()
PASS   : TranscribeJobTest::a_slot_of_progress_may_destroy_the_job()
PASS   : TranscribeJobTest::cleanupTestCase()
Totals: 21 passed, 0 failed, 0 skipped, 0 blacklisted, 17707ms

$ MALLOC_PERTURB_=165 "$B/tests/TranscribeJobTest"      # freed memory filled with 0x5a
PASS   : TranscribeJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more()
PASS   : TranscribeJobTest::the_job_destroyed_during_a_status_wait_adds_no_track()
PASS   : TranscribeJobTest::a_slot_of_progress_may_destroy_the_job()
PASS   : TranscribeJobTest::cleanupTestCase()
Totals: 21 passed, 0 failed, 0 skipped, 0 blacklisted, 17666ms
```

(The two blocks above are the runs made after the unfixed-job experiment below put the fixed file
back; the same 21/21 had already passed with the fix in place before it, at 18171 ms and 17827 ms.)

The three new slots really do fail on the unfixed job - the same test file, `TranscribeJob.cpp`
restored from the base (`git show HEAD:...`), the same build dir, poisoned heap:

```
$ grep -c "QPointer<TranscribeJob>" src/core/TranscribeJob.cpp
0
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"   # rebuild
$ MALLOC_PERTURB_=165 "$B/tests/TranscribeJobTest"
PASS   : TranscribeJobTest::one_request_at_a_time_and_a_late_answer_still_counts()
QFATAL : TranscribeJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more() Received signal 11
FAIL!  : TranscribeJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more() Received a fatal error.
Totals: 17 passed, 1 failed, 0 skipped, 0 blacklisted, 13067ms
Aborted (core dumped)                                     # exit 134
```

(The fixed file was put straight back and the tree rebuilt from it: `grep -c
"QPointer<TranscribeJob>" -> 2`, `100% tests passed, 0 tests failed out of 38` again, and `21 passed,
0 failed` again both with and without `MALLOC_PERTURB_=165` - the numbers in the block above. That
experiment is why the build dir still carries the name `lzb.K6H8DD`; nothing else about it changed.)

Demo render still works:

```
$ "$B/lmms render <worktree>/data/projects/demos/StrictProduction-DearJonDoe.mmp -f wav -o out.wav"
Done
-rw-rw-r-- 1 ... 36009048 Dec  3 07:13 out.wav
```

### Git

Branch `wp-1044-transcribejob-survive-being-destroyed`, created from the HEAD the worktree was left
at (`5e6ba6c61`, whose ancestry contains the stated base `9a9ce72ffde6` - `main` was not switched
to), one commit `WP-1044: TranscribeJob - stop at once when the job is destroyed mid-request`,
staging exactly `src/core/TranscribeJob.cpp`, `tests/src/core/TranscribeJobTest.cpp` and this task
file. Not pushed, not merged, no PR.

### Notes for the reviewer

* A live job is untouched by the guard: the slots that pin its messages and request counts
  (`submit_posts_the_transcribe_job`, `failed_job_reports_the_sidecar_message`,
  `the_done_snapshot_adds_one_note_track`, `progress_percent_from_the_snapshot`) pass unchanged, and
  the new slots show a destroyed job sending no second request (`requestCount()` stays at 1 for the
  submit cases and at 2 for the status and `progress()` cases).
* `poll()` still passes the member itself to `jobStatus()` - that call reads its `jobId` argument
  before it sends anything and only its own locals afterwards, so it is not the hazard `&m_jobId` is
  in `submitJob()`, which writes through its pointer after its wait. Left alone exactly as section 3
  says.
* Lifetime hazards outside `submit()` and `poll()` (`start()`, the setters) and anything GUI-side
  (a cancel button, the panel, WP-1033) are untouched, as the out-of-scope section states.
