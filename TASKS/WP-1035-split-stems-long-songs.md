---
id: WP-1035
title: a split started from a clip gets a one hour job timeout, so a normal song no longer fails with a timeout
phase: B
status: ready
depends_on: [WP-1011, WP-1012, WP-1025, WP-1026, WP-1034]
estimate_agent_hours: 0.5
human_review: none
touches: [src/gui/StemSplitProgressWindow.cpp, tests/src/core/StemSplitProgressWindowTest.cpp, TASKS/WP-1035-split-stems-long-songs.md]
---

## Context - why this exists
Bug found by a real run on 2026-11-30. `StemSplitProgressWindow::startStemSplit()` starts an
`ai::StemSplitJob` and leaves it at its **default** job timeout, so a normal song always ends like this:

```
sidecar job timed out after 300000 ms
```

while the sidecar is still working merrily. Measured in that run: **Demucs on the CPU needs more than 466 s for a
180 s song** — already past the 300000 ms (300 s) default. The sidecar itself gives its own jobs **1800 s**, so a job
that is genuinely stuck is over — with the *sidecar's* message — long before any longer deadline on the LMMS side is
ever reached. This package gives the job that `startStemSplit()` starts a timeout of **3600000 ms** (one hour); the
poll interval stays the default. Nothing else changes.

Existing code this package reuses (read it first, do not reimplement it):
`include/StemSplitProgressWindow.h` / `src/gui/StemSplitProgressWindow.cpp` (WP-1012 — `startStemSplit()`, the
anonymous namespace above it with `sidecarPortVariable` and `sidecarPortFromEnvironment()`, `letGoOfJob()`),
`include/StemSplitJob.h` / `src/core/StemSplitJob.cpp` (WP-1011/WP-1026 — `setJobTimeout()`, `jobTimeout()`,
`setPollInterval()`, `pollInterval()`, `start()`, and the defaults `defaultPollIntervalMs = 500` and
`defaultJobTimeoutMs = 300000`), and the five existing slots of
`tests/src/core/StemSplitProgressWindowTest.cpp`.

How the job uses those two numbers (verified in this tree, do not change it): `start()` starts the job's own clock and
arms the submit; `poll()` compares `m_clock.elapsed()` against the job timeout **before every status request** and
then fails with `sidecar job timed out after <jobTimeout> ms`; the poll timer is armed with the poll interval after
every answer. So the timeout has to be in place **before `start()`** — that is where this change belongs.

## Spec - normative (this task file is the contract)

### 1. Files — these two, and only these two
- `src/gui/StemSplitProgressWindow.cpp` — the change itself: a few lines.
- `tests/src/core/StemSplitProgressWindowTest.cpp` — one new slot (rule 5).
**No** other file: **not one line** of `include/StemSplitProgressWindow.h`, of `include/StemSplitJob.h`, of
`src/core/StemSplitJob.cpp` or of `tests/src/core/StemSplitJobTest.cpp` changes, no new file, no CMake line (no new
source file and no new test file), no new dependency. No new `#include` is needed in
`src/gui/StemSplitProgressWindow.cpp`: `StemSplitJob.h` is already included there.
(+ `TASKS/WP-1035-split-stems-long-songs.md` with the Handoff report filled.)

### 2. The change: one hour for the job of a split started from a clip
In `StemSplitProgressWindow::startStemSplit()`, the `ai::StemSplitJob* job` that is created there is given its
timeout through the setter that already exists, before the `job->start()` that is already there:

- the value is **3600000** milliseconds — one hour,
- the setter is `setJobTimeout()`, called on that job,
- the call comes **before `start()`** (the deadline is counted from `start()`, and the job is polled from its first
  request on),
- the **poll interval is not touched**: the job keeps its default, and `setPollInterval()` is not called in
  `startStemSplit()`.

A named constant in the anonymous namespace of the `.cpp` (next to `sidecarPortVariable`) is the nicest spelling, e.g.

    constexpr int splitStemsJobTimeoutMs = 3600000;

but how you spell it is yours — the behaviour above is the contract. The job is null when the environment gives no
usable port, so the call goes only to a job that exists, exactly where the existing code already knows that. Write a
comment there saying why an hour: the measured 466 s for a 180 s song, and the sidecar's own 1800 s limit that ends a
stuck job first with its own message.

### 3. What stays exactly as it is
- `ai::StemSplitJob` and its defaults: a job that nobody started through `startStemSplit()` still reports
  `jobTimeout()` 300000 and `pollInterval()` 500. Do not move the long timeout into the job class, its constructor or
  its defaults — the hour belongs to the split started from a clip, and `tests/src/core/StemSplitJobTest.cpp`
  (which compares `jobTimeout()` with 300000 and `pollInterval()` with 500) has to keep passing.
- `startStemSplit()` keeps its order and its gate: the clip is asked first (`canSplitStems()` → `nullptr` for a clip
  without audio, before the port is looked at), then the port, then the window is shown, then `job->start()`.
- the window and everything it shows: window title `Split stems`, the one percent line `0%` before any progress, the
  empty error line, the `Cancel` button, the non-modal window, `startStemSplit()`'s `nullptr` for a clip that cannot
  be split, and the error line `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` when there is no usable port;
- `Cancel`, closing the window and a finished job still let go of the job (disconnect, stop polling, `deleteLater()`).

### 4. Behaviour that must not change
- With no usable port there is still **no job at all**: same visible window, same error line, nothing is asked
  anywhere. Nothing may be called on a null job.
- The job is started: after `startStemSplit()` for a splittable clip with a usable port, the window has a job and that
  job is running.
- A split that fails still shows the sidecar's own message in the error line, and the window stays visible.

### 5. The test
Keep the five existing slots of `tests/src/core/StemSplitProgressWindowTest.cpp` with their names and what they
check — `can_split_stems_only_for_clips_with_a_file_sample`,
`window_shows_percent_and_error_from_the_job`,
`cancel_closes_the_window_and_gives_up_the_job`,
`no_sidecar_port_shows_the_error_only`,
`the_finished_job_mutes_only_the_clip_that_was_split` — and add exactly one new slot, spelled like this:

- `the_split_stems_job_gets_a_one_hour_timeout` — start a split for a clip that has a WAV sample file with audio in it
  (`writeWav()` + `setSampleFile()`, `LMMS_AI_SIDECAR_PORT` set to any usable port), take the started job out of the
  window (`window->findChild<lmms::ai::StemSplitJob*>()` — the window owns the job as a child), and compare
  `jobTimeout()` with 3600000, `pollInterval()` with 500 and `running()` with true. Then construct a
  `lmms::ai::StemSplitJob` by hand and compare its `jobTimeout()` with 300000 and its `pollInterval()` with 500: the
  long timeout belongs to the split started from a clip, not to the class. Delete the window (and with it its job) at
  the end.

**Do not process events in that slot** between `startStemSplit()` and the `delete`: the submit timer is armed for 0 ms,
so an event loop would let a request leave. Reading the two numbers off the started job is how the timeout is proven —
it needs no sidecar and no hour of waiting, and no connection is attempted anywhere.

## Acceptance criteria
Every one checked, with the commands and their output in the handoff report.
1. `B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B")` succeeds, its log
   `"$B/lz_build.log"` has **0 `warning:` lines**, and
   `cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8` reports 100 % passed —
   including `StemSplitProgressWindowTest` with the new slot and `StemSplitJobTest`.
2. Only the two files of rule 1 changed (plus your task file); `include/StemSplitProgressWindow.h`,
   `include/StemSplitJob.h`, `src/core/StemSplitJob.cpp`, `tests/src/core/StemSplitJobTest.cpp` and every CMake file
   are untouched.
3. The started job of a split through `startStemSplit()` reports `jobTimeout()` **3600000** and
   `pollInterval()` **500**, and `running()` true — paste the QtTest output of the new slot.
4. A `lmms::ai::StemSplitJob` that was not started by `startStemSplit()` still reports `jobTimeout()` **300000** and
   `pollInterval()` **500**.
5. `setJobTimeout()` is called in `startStemSplit()` on that job and **before** `job->start()`; `setPollInterval()` is
   not called there; `#include` lines were added to `src/gui/StemSplitProgressWindow.cpp`: **none**.
6. Nothing else about the split changed: the existing five slots still pass, a window without a port still shows
   `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` and has no job, and a clip without audio still gets no window at
   all.

## Out of scope
- Any change to `ai::StemSplitJob`, its defaults, its `poll()`/`submit()`/timeout message, or `AiSidecarClient`:
  not one line. The job timeout of a split started from a clip is the only thing this package sets.
- A configurable or environment-controlled timeout, a timeout per song length, a progress-based timeout, a retry, a
  resume, a "keep waiting" button.
- Anything the user sees: window layout, texts, percent line, error line, `Cancel`, a notification, a tray icon.
- Starting/stopping the sidecar, its own 1800 s job limit (that is the sidecar's), its job queue, GPU backends.
- Cancelling a running job from the window beyond the existing `Cancel`, and any change to what Cancel does.
- WP-1034's mute of the split clip, the stem import, the residual track, provenance.

## Git
- Branch `wp-1035-split-stems-long-songs` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1035: give a split started from a clip a one hour job timeout`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1035-split-stems-long-songs.md` with the handoff
  filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1035-split-stems-long-songs` from the integration-base HEAD
(`a82ee4e7b WP-1023: ...`). Commit `WP-1035: give a split started from a clip a one hour job
timeout`. Not pushed, not merged.

### What changed
- `src/gui/StemSplitProgressWindow.cpp` — `constexpr int splitStemsJobTimeoutMs = 3600000;` in the
  anonymous namespace next to `sidecarPortVariable` (comment: measured 466 s for a 180 s song,
  sidecar's own 1800 s ends a stuck job first), and `job->setJobTimeout(splitStemsJobTimeoutMs);`
  in `startStemSplit()` right before the existing `job->start()`, inside the existing `if (job)`
  gate. No new `#include`, `setPollInterval()` not called there.
- `tests/src/core/StemSplitProgressWindowTest.cpp` — the five existing slots untouched, exactly
  one new slot `the_split_stems_job_gets_a_one_hour_timeout` as specified (no events processed
  between `startStemSplit()` and `delete window`).

### 1. Build, 0 warnings, full ctest green
```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
BUILD_DIR=/home/shubhankar_dgx/qwen-scratch/par/WP-1035-split-stems-long-songs/build/lzb.kkPPlo   (exit code 0)

$ grep -c "warning:" "$B/lz_build.log"
0

$ cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8
...
32/33 Test #30: StemSplitJobTest .................   Passed   15.35 sec
33/33 Test  #3: AiSidecarClientTest ..............   Passed   15.91 sec

100% tests passed, 0 tests failed out of 33

Total Test time (real) =  15.91 sec
```
`StemSplitProgressWindowTest` and `StemSplitJobTest` are both in that 33 and both passed.

### 2. Only the two files of rule 1 changed
```
$ git status --short
 M src/gui/StemSplitProgressWindow.cpp
 M tests/src/core/StemSplitProgressWindowTest.cpp
?? TASKS/WP-1035-split-stems-long-songs.md          (this file, handoff filled)

$ git diff --stat
 src/gui/StemSplitProgressWindow.cpp            | 13 ++++++
 tests/src/core/StemSplitProgressWindowTest.cpp | 56 ++++++++++++++++++++++++++
 2 files changed, 69 insertions(+)
```
`include/StemSplitProgressWindow.h`, `include/StemSplitJob.h`, `src/core/StemSplitJob.cpp`,
`tests/src/core/StemSplitJobTest.cpp` and every CMake file: not in the diff, untouched.

### 3. + 4. The started job reports 3600000 / 500 / running; a job by hand keeps 300000 / 500
QtTest output of the new slot (full run of the test binary):
```
$ QT_QPA_PLATFORM=offscreen "$B/tests/StemSplitProgressWindowTest"
...
PASS   : StemSplitProgressWindowTest::can_split_stems_only_for_clips_with_a_file_sample()
PASS   : StemSplitProgressWindowTest::window_shows_percent_and_error_from_the_job()
PASS   : StemSplitProgressWindowTest::cancel_closes_the_window_and_gives_up_the_job()
PASS   : StemSplitProgressWindowTest::no_sidecar_port_shows_the_error_only()
PASS   : StemSplitProgressWindowTest::the_finished_job_mutes_only_the_clip_that_was_split()
QDEBUG : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout() the started job: jobTimeout() 3600000, pollInterval() 500, running() true
QDEBUG : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout() a job by hand: jobTimeout() 300000, pollInterval() 500
PASS   : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 481ms
```
`StemSplitJobTest` (which still compares `jobTimeout()` with 300000 and `pollInterval()` with
500, untouched) stays green on its own too:
```
$ QT_QPA_PLATFORM=offscreen "$B/tests/StemSplitJobTest"
...
Totals: 16 passed, 0 failed, 0 skipped, 0 blacklisted, 15324ms
```

### 5. `setJobTimeout()` before `start()`, no `setPollInterval()`, no new include
The whole diff of the `.cpp` (both hunks - no `#include` line appears in it):
```
$ git diff -- src/gui/StemSplitProgressWindow.cpp
@@ -48,6 +48,14 @@ namespace
 constexpr auto sidecarPortVariable = "LMMS_AI_SIDECAR_PORT";
+constexpr int splitStemsJobTimeoutMs = 3600000;   (+ its comment)
@@ -190,6 +198,11 @@ StemSplitProgressWindow* StemSplitProgressWindow::startStemSplit(...)
 	window->show();
 	if (job)
 	{
+		job->setJobTimeout(splitStemsJobTimeoutMs);
 		job->start();
 	}
```
`grep -n "setPollInterval" src/gui/StemSplitProgressWindow.cpp` answers only the one pre-existing
call in `letGoOfJob()` (line 275), not in `startStemSplit()`; `setJobTimeout()` appears once,
at line 205, directly above `job->start()`.

### 6. Nothing else about the split changed
The five existing slots pass unchanged (see the QtTest run above), including
`no_sidecar_port_shows_the_error_only` - with no usable port the window still shows
`no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` and has no job - and
`can_split_stems_only_for_clips_with_a_file_sample` / the "clip that cannot be split gets
nothing at all" part of `no_sidecar_port_shows_the_error_only` (a clip without audio gets no
window). `StemSplitJobTest`'s 16 slots all pass as before.

### Out of scope / PROPOSE notes
Nothing outside scope was touched; no `PROPOSE:` notes.
