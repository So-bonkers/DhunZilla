---
id: WP-1025
title: StemSplitJob - survive being destroyed while the job is waiting for the sidecar
phase: B
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [src/core/StemSplitJob.cpp, tests/src/core/StemSplitJobTest.cpp]
---

## Context - why this exists

`StemSplitJob` (WP-1011) drives the sidecar through `AiSidecarClient` (WP-1005). Both calls it makes,
`submitJob()` and `jobStatus()`, are **synchronous**: inside `requestJsonObject()` in
`src/core/AiSidecarClient.cpp` the client arms a `QTimer`, waits with a nested `QEventLoop` (`loop.exec()`) and
returns the answer. That nested loop keeps processing events - posted deletions among them. So the whole
`submit()` / `poll()` body runs with an event loop open underneath it, and anything that happens in that window
can destroy the job object *while its own member function is still on the stack*:

* the user clicks **Cancel** in the job panel (WP-1012) and the panel's slot deletes the job,
* the sample clip whose context menu started the job is deleted, or the project window / the `Song` goes away,
* a `deleteLater()` posted from any of those slots - a deferred delete posted **inside** the nested loop is
  executed **by that same loop**, so the object is gone before `submitJob()` returns, and
* a slot connected to the job's own `progress()` signal deletes the job, and `poll()` then keeps going.

That is not hypothetical: on `main` at `0844c7b31226` a probe that lets a `deleteLater()` land while a submit is
being held off crashes the test binary with signal 11 (a direct `delete` from a timer armed before the call
crashes the same way). The members `m_jobId`, `m_pollTimer`, `m_clock`, `m_running` and the `emit` all touch freed
memory. (The probe was run on `0844c7b31226`; `StemSplitJob.cpp`, its header and its test file are unchanged since,
so the bug is there in the same shape on `20aa3e9808fc`, the base of this task.)

The fix is small and belongs in one file: `src/core/StemSplitJob.cpp`. **Do not touch the header, the client, the
timers or the protocol.** `include/StemSplitJob.h` stays byte-identical - the guard is a local, not a member.
This package depends on nothing else (the bug and the fix are both inside WP-1011's job); it is `WP-1012`, the job
panel with its Cancel button, that depends on this one - its slots are exactly the "something destroyed the job
from inside the wait" case.

Existing code to read first (reuse, do not reimplement): `src/core/StemSplitJob.cpp` itself (`submit()`,
`poll()`, `succeedWith()`, `failWith()`), `src/core/AiSidecarClient.cpp` (where the nested loop lives - you are
not changing it), and the `FakeSidecar` + `pumpUntil` + snapshot helpers already in
`tests/src/core/StemSplitJobTest.cpp` - your new test slots use exactly those, no new fixture.

## Spec - normative (this task file is the contract)

### Files (these 2 source files, plus the task file; stage no others)
The hidden check's scope rule allows exactly `src/core/StemSplitJob.cpp` and
`tests/src/core/StemSplitJobTest.cpp` (plus the task file). `include/StemSplitJob.h`,
`include/AiSidecarClient.h`, `src/core/AiSidecarClient.cpp`, `src/core/CMakeLists.txt` and
`tests/CMakeLists.txt` must be **unchanged**. The test file may only grow - the check rejects a single deleted or
modified line in it, so **append new slots, keep every existing slot as it is.**

### 1. The guard: a `QPointer` of `this`, checked after every blocking call
Add `#include <QPointer>` to `src/core/StemSplitJob.cpp`. In `submit()` and in `poll()`, before the blocking
client call, take a guard of this object:

```cpp
const QPointer<StemSplitJob> self = this;
```

A `QPointer` is reset to null by `QObject`'s destructor, so `self.isNull()` afterwards says whether this object is
still alive. `self` is a local `const QPointer<StemSplitJob>` - do not add a member, and do not use `this`
pointers, flags or `deleteLater()` tricks instead.

### 2. `submit()`: the job id never arrives through the member
Today the submit writes straight into the member:

```cpp
if (!submitJob(m_port, "demucs", "separate", params, &m_jobId, &error))
```

That is forbidden - `submitJob()` writes through that pointer *after* its own wait, so a job destroyed during the
wait would be written into freed memory. Receive the id into a local `QString` and only store it in the member
after the object turned out to be alive:

```cpp
QString jobId;
if (!submitJob(m_port, "demucs", "separate", params, &jobId, &error))
{
        if (self.isNull()) { return; }      // gone: no message, no signal
        failWith(error);
        return;
}
if (self.isNull()) { return; }              // gone: no id stored, no poll timer armed
m_jobId = jobId;
m_pollTimer.start(m_pollIntervalMs);
```

The string `&m_jobId` must not appear anywhere in `src/core/StemSplitJob.cpp` afterwards (the check greps the
whole file, comments included - so do not name it in a comment either).

`submitJob()` comes back in two different ways, so it needs **two `if (self.isNull())` of its own**, one per way -
as in the snippet above, one inside the error branch and one after it:

* **in the error branch**: an `if (self.isNull()) { return; }` strictly between the `submitJob(` line and the
  `failWith(error);` line - a refused submit must not report a failure through a job that is gone;
* **on the success path**: a second `if (self.isNull()) { return; }` strictly between that `failWith(` line and
  `m_jobId = jobId;`.

Both are required and neither can stand in for the other: the error branch ends in a `return`, so a single check
after the branch never runs when the submit was refused, and a single check inside the branch never runs when it
succeeded. `m_jobId = jobId;` and the re-arm `m_pollTimer.start(m_pollIntervalMs);` must both come after the
second check. The acceptance probes read those positions, not just the presence of a check. They look at the code only:
comments are blanked first, so write any comment you like on or around a guard (the one exception is the whole-file rule
for `&m_jobId` above).

### 3. `poll()`: the answer is dropped, and nothing is re-armed, when the job is gone
Same shape around `jobStatus(m_port, m_jobId, &status, &error)` - and, as in `submit()`, that call needs **two
`if (self.isNull())` of its own**, one per way it comes back, plus the one after the progress signal:

* **in the error branch**: an `if (self.isNull()) { return; }` strictly between the `jobStatus(` line and the
  `failWith(error);` line - a status request that was refused (an HTTP status other than 200) or whose connection
  died must not report a failure through a job that is gone: no `failWith()`, so no `failed()` and no message;
* **on the success path**: a second `if (self.isNull()) { return; }` strictly between that `failWith(` line and the
  first line that looks at the answer, `const QString state = status.value("state").toString();` - the snapshot is
  dropped whole: **no stem track is added, no mixer channel is created, no `finished()`, no `failed()`, no
  `progress()`**;
* after the synchronous `emit progress(percentOf(progressValue.toDouble()));`, a third `if (self.isNull())` before
  re-arming: a slot of that very signal may have destroyed the job. The `isNull()` check must come strictly between
  the `emit progress(` line and the `m_pollTimer.start(` re-arm.

Again the two guards around `jobStatus()` are separate checks, and the acceptance probes read those positions: the
error branch ends in a `return`, so one check placed after the branch is no guard at all for a refused request, and
one placed inside it is no guard for a request that was answered.

`poll()` may keep passing the member itself - `jobStatus(m_port, m_jobId, &status, &error)` is not the hazard
`&m_jobId` is: `jobStatus()` in `src/core/AiSidecarClient.cpp` reads its `jobId` argument exactly once, in
`const QString path = QStringLiteral("/jobs/") + jobId;`, before it sends anything, and after its wait it uses only
`path` and `url`, which are its own locals. Nothing of the job is read inside the wait there. `submitJob()` is the
opposite case - it writes through the pointer it is given, *after* its wait - which is why section 2 forbids
`&m_jobId` and this section leaves the call alone.

A slot of `finished()` or `failed()` may destroy the job too: after either `emit` nothing of the object may be touched
any more, neither in `succeedWith()` / `failWith()` after their `emit` nor in `submit()` / `poll()` after calling them.
(That is how the code is written today - keep it so: no statement after those emits, and a plain `return` after the calls.)

Nothing of the object may be touched between a blocking call and its check - no member read, no `emit`, no timer
call. Keep the deadline check where it is (before the request), keep the state handling, the strings and the
percent arithmetic exactly as they are.

### 4. What stays exactly as it is
Signals, their order and their payload, all message strings (`job %1 failed: %2`, `no result for job %1`,
`no stems.json for job %1`, `job %1 cancelled`, `sidecar job timed out after %1 ms`), the request count (one
`POST /jobs`, then one `GET /jobs/<id>` per poll, one at a time), the timeout behaviour, `start()`'s
one-job-per-object rule, `running()`, the `input` / `stems_json` names: **unchanged**. A job that is *not*
destroyed must behave exactly as before - the hidden check pins the messages and the request counts of a live job.
A guard must never change what a live job does; it only stops the code that would touch a dead one.

### 5. `tests/src/core/StemSplitJobTest.cpp` - append exactly these three slots
Add three new test slots to the existing `StemSplitJobTest`, named **verbatim** as follows (the check greps for
these names). Use the `FakeSidecar` already in that file - it needs no new helper and no changed line, it can
already hold an answer back:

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

So `fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 500});` records the request at once and writes the answer 500 ms
later: the job is provably still inside the client's nested event loop when the delete is armed (the reference arms
it with a 150 ms `QTimer::singleShot`). `requestCount()` is how many requests arrived; `answer = false` is the
never-answer case (the client's own timeout) and none of the three slots needs it.

* `the_job_destroyed_during_the_submit_wait_sends_nothing_more()` - the submit answer is held; the job is
  destroyed while the request is out (once with a direct `delete`, once with `deleteLater()` forced through
  `QCoreApplication::sendPostedEvents(job, QEvent::DeferredDelete)`); afterwards the sidecar saw the `POST` and
  nothing else - no `GET /jobs/...` - and the song still has the tracks it had before.
* `the_job_destroyed_during_a_status_wait_adds_no_tracks()` - the job is destroyed while a status request is held
  open with a `done` answer carrying a real bundle: no stem track and no mixer channel is added.
* `a_slot_of_progress_may_destroy_the_job()` - a lambda connected to `StemSplitJob::progress` deletes the job;
  the job must not crash, must not add tracks and must not keep polling.

Drive the destruction with something that runs inside the nested loop (`QTimer::singleShot(150, ...)` before the
blocking call is what the reference uses) - never delete from the test body itself, that is not the bug. After the
job is gone your slot must not use the `job` pointer again either: assert on `fake.requestCount()`, on the song, on
signal spies - never on the destroyed job. `StemSplitJobTest` is run twice, the second time with
`MALLOC_PERTURB_=165`, which fills freed memory with `0x5a`; a slot that reads the job back after destroying it and
only looks fine because the block still held its old bytes fails there (acceptance 16).

## Acceptance criteria (what the hidden check asserts, one line each)
1. `scope_only_allowed_files` - only the two files above changed; `submodules_untouched`.
2. `scope_out_of_scope_paths_untouched` - header, client, both `CMakeLists.txt` unchanged.
3. `additive_tests_src_core_StemSplitJobTest_cpp` - no line deleted from the test file.
4. `uses_qpointer_of_the_job` - `QPointer<StemSplitJob>` appears in `src/core/StemSplitJob.cpp`.
5. `includes_qpointer` - `#include <QPointer>` appears in it.
6. `no_job_id_received_through_the_member` - `&m_jobId` does not appear in it at all.
7. `change_stays_small` - at least 5 and at most 80 added lines, and at most 12 deleted lines, in
   `src/core/StemSplitJob.cpp` (a real guard is a handful of lines; a rewrite is not this task).
8. `submit_job_id_is_stored_only_after_a_self_check` - in `submit()`, an `isNull()` check after the `submitJob(`
   call and before the write to `m_jobId`.
9. `poll_re_arms_only_after_a_self_check` - in `poll()`, an `isNull()` check between `emit progress(` and the
   `m_pollTimer.start(` re-arm.
10. `submit_error_branch_has_its_own_self_check` - in `submit()`, an `isNull()` strictly between the `submitJob(`
    line and the next `failWith(` line.
11. `submit_success_path_has_its_own_self_check` - in `submit()`, another `isNull()` strictly between that
    `failWith(` line and `m_jobId = jobId;`.
12. `poll_error_branch_has_its_own_self_check` - in `poll()`, an `isNull()` strictly between the `jobStatus(` line
    and the next `failWith(` line.
13. `poll_success_path_has_its_own_self_check` - in `poll()`, another `isNull()` strictly between that `failWith(`
    line and the first line that uses the answer, `const QString state = status.value("state").toString();`.
14. `test_has_the_three_new_slots` - the three slot names from section 5 are in the test file, and
    `new_slots_destroy_and_assert` - each of the three bodies contains a `delete` or `deleteLater` and looks at
    `requestCount()` or the song's `tracks`. `new_slots_fail_on_the_unfixed_job` - `StemSplitJobTest` with your slots,
    built against the **unfixed** `StemSplitJob.cpp` of the base and run with `MALLOC_PERTURB_=165`, fails or crashes
    (the file as a whole; not every slot has to).
15. `build_ok`, `build_warning_free`, `unit_tests_pass`, `StemSplitJobTest_pass`, `demo_render_ok` - the standard
    gates: no new compiler warning, every unit test in `tests/CMakeLists.txt` green.
16. `new_slots_green_with_poisoned_heap` - `StemSplitJobTest` is run a second time started with
    `MALLOC_PERTURB_=165`, which fills freed memory with `0x5a`: all 15 slots of that file (the 12 that are
    already there plus your 3), must still pass. A
    slot that destroys the job must not touch the job pointer afterwards - in the test just as in the job - because
    reading freed memory back as it was is not proof that nothing was read.
17-29. thirteen hidden probe slots against a fake sidecar, each destroying the job at one point: during the submit
    wait (direct `delete`, and `deleteLater()`), during a refused submit, during a status request answered
    `running` / `done` / `failed` / refused with HTTP 500 (an `error` body, so `jobStatus()` really comes back
    false) / with the connection dropped, from a slot of `progress()`, of `finished()` and of `failed()`, plus two
    probes that a live job still reports the same messages and the same request counts. For every destroyed case:
    no crash, no further request, no signal, no track added. The thirteen run as one binary; the two live-job
    guards are its first slots so a crash later cannot hide them, and it runs with `MALLOC_PERTURB_=165`, which
    fills freed memory with `0x5a` - touching a destroyed job reads garbage instead of the object's own old bytes.

## Out of scope
* `include/StemSplitJob.h`, `AiSidecarClient` (both the header and the `.cpp`), the timers, the protocol, the
  state machine, the strings, the timeout rule - all unchanged.
* Cancelling a job, a cancel button, the job panel, WP-1012's context menu, `launchSidecar()`: nothing here.
* Making the client asynchronous, threads, a `QFuture`, or moving the work out of the GUI thread.
* General lifetime management of the job by whoever owns it (parents, `QObject` ownership, smart pointers in the
  panel): this package only makes the job safe *after* someone destroys it.
* Other lifetime hazards outside `submit()` and `poll()` (`start()`, `setPollInterval()`, the setters).

## Git
* Branch: `wp-1025-stemsplitjob-survive-being-destroyed`, created from the current HEAD (the integration base: do not switch to main first) at `20aa3e9808fc`.
* One commit, message `WP-1025: StemSplitJob - stop at once when the job is destroyed mid-request` (the repo's
  `WP-XXXX: imperative summary` style)
* Stage explicit paths only (never `git add -A`): the two source files above **plus this task file** (the
  `TASKS/WP-1025-*.md` you are reading, with the handoff report filled in). Those three paths and nothing else -
  the scope rule rejects any other. The task file really is part of the commit.
* Do not push, do not merge, do not open a PR.

## Handoff report - completed by the agent

### What changed - the two allowed files and nothing else

`git status` before the commit:

```
 M src/core/StemSplitJob.cpp
 M tests/src/core/StemSplitJobTest.cpp
?? TASKS/WP-1025-stemsplitjob-survive-being-destroyed.md
$ git diff --numstat
40	1	src/core/StemSplitJob.cpp
197	0	tests/src/core/StemSplitJobTest.cpp
```

`src/core/StemSplitJob.cpp` (+40 / -1, so inside the 5..80 added / <=12 deleted window):

* `#include <QPointer>` after `<QJsonValue>`.
* `submit()`: a local `const QPointer<StemSplitJob> self = this;` before the call; the job id now comes
  back through a local `QString jobId` and is written into the member only after the success-path
  guard, so nothing writes through a member of a job that died during the wait. The string
  `&m_jobId` appears nowhere in the file, comments included (`grep -c "&m_jobId" -> 0`).
* `poll()`: the same local guard, taken before `jobStatus()`.
* Five guards, at the positions section 2 and 3 ask for:
  `submit()` error branch (between the `submitJob(` line and `failWith(error);`), `submit()` success
  path (between that `failWith(` line and `m_jobId = jobId;`, which is itself followed by the
  unchanged `m_pollTimer.start(m_pollIntervalMs);`); `poll()` error branch (between the `jobStatus(`
  line and `failWith(error);`), `poll()` success path (between that `failWith(` line and
  `const QString state = status.value("state").toString();` - the snapshot is dropped whole), and
  after `emit progress(...)` before the re-arm. Nothing of the object is touched between a blocking
  call and its check.
* Signals, their order, every message string, the request counts, the deadline rule, `start()`'s
  one-job-per-object rule, `running()`, `input`/`stems_json`: untouched. No statement was added
  after the `emit` in `succeedWith()` / `failWith()`.

`tests/src/core/StemSplitJobTest.cpp` (+197 / **-0**, purely additive - no line of any existing slot
changed or deleted): the three slots named verbatim in section 5 -
`the_job_destroyed_during_the_submit_wait_sends_nothing_more()` (direct `delete` from a
`QTimer::singleShot(200, ...)` armed after `start()`, then the same case with `deleteLater()` forced
through `QCoreApplication::sendPostedEvents(job, QEvent::DeferredDelete)`),
`the_job_destroyed_during_a_status_wait_adds_no_tracks()` (a `done` snapshot naming a real
two-stem bundle, held open with `delayMs = 600`), and `a_slot_of_progress_may_destroy_the_job()`
(a lambda connected to `StemSplitJob::progress` that deletes the job). They use only the existing
`FakeSidecar`, `pumpEventsFor`, `doneSnapshot`, `writeWav`/`writeFile` helpers - no new fixture, no
changed helper. The destruction is never done from the test body; after it the job pointer is never
used again (`job = nullptr`), and the assertions are on `fake.requestCount()`, the request lines, the
signal spies, `song->tracks().size()` and `Engine::mixer()->numChannels()`.

### Acceptance evidence (real output)

Build, warning-free, and the whole unit-test suite (`lz_build.sh --test` runs ctest too):

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
BUILD_DIR=<worktree>/build/lzb.xGyvTN
$ grep -E "tests passed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 26
$ grep -ci "warning:" "$B/lz_build.log"
0
```

`StemSplitJobTest` (12 slots that were there + the 3 new ones), `export QT_QPA_PLATFORM=offscreen`:

```
$ "$B/tests/StemSplitJobTest"
PASS   : StemSplitJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more()
PASS   : StemSplitJobTest::the_job_destroyed_during_a_status_wait_adds_no_tracks()
PASS   : StemSplitJobTest::a_slot_of_progress_may_destroy_the_job()
Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 13206ms
$ MALLOC_PERTURB_=165 "$B/tests/StemSplitJobTest"
Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 13326ms
```

The new slots really do fail against the unfixed job - same test file, `StemSplitJob.cpp` restored
from the base, run with the poisoned heap:

```
$ MALLOC_PERTURB_=165 "$B/tests/StemSplitJobTest"      # base StemSplitJob.cpp, new tests
PASS   : StemSplitJobTest::start_without_an_event_loop_still_submits_once()
QFATAL : StemSplitJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more() Received signal 11
FAIL!  : StemSplitJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more() Received a fatal error.
Totals: 11 passed, 1 failed, 0 skipped, 0 blacklisted, 8755ms
```

(The fix was put back immediately afterwards; the numbers above are from that restored tree.)

Demo render still works:

```
$ "$B/lmms render <worktree>/data/projects/demos/StrictProduction-DearJonDoe.mmp -f wav -o out.wav"
Done                     -> out.wav, 36009048 bytes
```

### Notes for the reviewer

* The task file as installed on disk is what this handoff implements. The copy of WP-1025 I was
  handed in the prompt at the start of the session was a different, shorter text ("Own the task's
  lifetime", "the answer is not new state on the job", "Do not change production code", branch
  `WP-1025`), and its advice is the opposite of section 1-3 here. Following the on-disk contract,
  an early edit to `include/StemSplitJob.h` and a fourth test slot made under the other text were
  reverted before the commit: the header, `AiSidecarClient.{h,cpp}` and both `CMakeLists.txt` are
  byte-identical to the base, and the file has exactly the 15 slots. Worth knowing if the harness
  generates both variants.
* Branch `wp-1025-stemsplitjob-survive-being-destroyed` from the current HEAD (`5f15e659e`, whose
  ancestry contains the stated base `20aa3e9808fc`), one commit, not pushed, not merged.
