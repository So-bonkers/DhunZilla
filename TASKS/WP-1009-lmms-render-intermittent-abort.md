---
id: WP-1009
title: AudioEngineWorkerThread::quit() wakes its worker - headless renders stop being aborted at teardown
phase: A
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/AudioEngineWorkerThread.h, src/core/AudioEngineWorkerThread.cpp, tests/src/core/AudioEngineTeardownTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`lmms render` finishes the WAV, prints the last progress line and then, sometimes, dies with
`QThread: Destroyed while thread is still running` and exit code 134 (SIGABRT). The loop's check library papers over it
by retrying such aborts (`render_ok_quiet`). This package fixes the thread that does it, so headless renders exit 0 on
the first attempt and the retry stops being needed.

The thread is an `AudioEngineWorkerThread` (there is no other QThread that can still be running when a headless render
goes down: the render job itself has finished, the dummy audio device is stopped, and the dummy MIDI client has no
thread). `AudioEngine`'s constructor starts `m_numWorkers` of them and they are its QObject children, so
`Engine::destroy()` -> `delete s_audioEngine` -> `~AudioEngine()` destroys them (`include/AudioEngineWorkerThread.h`
and the constructor in `src/core/AudioEngine.cpp`). Verified behaviour of the current code
(read it, it is short):

- `AudioEngineWorkerThread::quit()` in `src/core/AudioEngineWorkerThread.cpp` sets `m_quit = true` and resets the job
  queue. It never wakes the worker: a worker sits in `queueReadyWaitCond->wait( &m )` where `m` is a `QMutex` LOCAL to
  `run()`, so `quit()` cannot synchronise with it at all.
- `~AudioEngine()` in `src/core/AudioEngine.cpp` (do not change it) quits every worker, then calls
  `AudioEngineWorkerThread::startAndWaitForJobs()` - which happens to wake everybody - and then waits 500 ms per
  worker. A worker that was not inside `wait()` at that moment - it was still inside `globalJobQueue.run()` or about to
  enter `wait()` - sleeps through that wake-up, its `wait( 500 )` times out, and the destructor of the child `QThread`
  aborts the process. That is the race; how often it is hit depends on scheduling, which is why it looks intermittent.
  Verified here: the missing wake-up is 100% reproducible in a unit test, the render abort is scheduling-dependent and
  did not come up in 59 renders of `data/projects/demos/Ashore.mmpz` on this machine - the loop reports about one in ten
  of its headless renders, which is why its checks retry it. The unit test, not a render loop, is the evidence.

Existing code this package reuses/keeps (read first, do not reimplement): `AudioEngineWorkerThread`
(`include/AudioEngineWorkerThread.h`), `AudioEngineWorkerThread::startAndWaitForJobs()` and the static
`queueReadyWaitCond`, `~AudioEngine()`, `AudioDevice::stopProcessingThread` (`src/core/audio/AudioDevice.cpp`) as an
example of joining a thread; the QtTest file layout of `tests/src/core/SongLoadTest.cpp` (a `Q_OBJECT` test class,
private slots, `QTEST_GUILESS_MAIN`, the GPL header).

Pitfall (verified) for the test: do NOT start the engine in the new test. While an audio device runs, every rendered
period calls `AudioEngineWorkerThread::startAndWaitForJobs()`, which wakes EVERY worker (a few times per 6 ms period) -
so a worker created in a test with `Engine::init(true)` is woken by the mixer anyway and a `quit()` that never wakes
anybody still looks correct. `AudioEngine::stopProcessing()` is private, so the device cannot be stopped from a test.
A worker only needs the static job queue and the static wait condition: create them with
`new AudioEngineWorkerThread(nullptr)` (the constructor uses that pointer only as the QObject parent). Verified: with
no engine running the missing wake-up is completely reproducible.

## Spec - normative (this task file is the contract)

### Files (these 4 source files, plus the task file; stage no others)
- `include/AudioEngineWorkerThread.h` - add `#include <QMutex>` before `#include <QThread>` and add ONE private data
  member `QMutex m_waitMutex;` directly after `volatile bool m_quit;`. Nothing else in the file changes; at most 12
  added plus removed lines.
- `src/core/AudioEngineWorkerThread.cpp` - `quit()` and `run()` only (see Behaviour); at most 45 added plus removed
  lines, no other function, no reformatting.
- `tests/src/core/AudioEngineTeardownTest.cpp` (new) - QtTest class `AudioEngineTeardownTest`,
  `QTEST_GUILESS_MAIN(AudioEngineTeardownTest)`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/AudioEngineTeardownTest.cpp` directly after
  `	src/core/AudioBufferTest.cpp`.
(+ `TASKS/WP-1009-lmms-render-intermittent-abort.md` with the Handoff report filled.)

### Behaviour
1. `AudioEngineWorkerThread::quit()` keeps `m_quit = true` and `resetJobQueue()`, in that order, and then wakes the
   workers that are waiting for jobs: lock the worker's own `m_waitMutex`, then call `queueReadyWaitCond->wakeAll()`.
   The wake-up must be inside `quit()` and must happen while `m_waitMutex` is held: either a NAMED locker
   (`QMutexLocker locker( &m_waitMutex );`, the intended way) or `m_waitMutex.lock();`, in the same block and before
   `wakeAll()`, with no unlock in between. Waking a single waiter is NOT enough - `quit()` has to wake all of them
   (`wakeAll`), so that every worker of the engine can be joined.
2. `run()` waits on the member: `queueReadyWaitCond->wait( &m_waitMutex );` - there is no `QMutex` local to `run()`
   anymore. The quit flag is checked while `m_waitMutex` is held and before `wait()` is entered, so a worker whose
   `quit()` was called before it started waiting leaves `run()` without ever waiting. Everything else in `run()` stays:
   `disableDenormals()` first (before the mutex is locked), and `globalJobQueue.run()` after every wake-up. `run()` holds `m_waitMutex`
   whenever it calls `wait()`, and `wait()` gets no time-out. Whether `m_waitMutex` stays locked during
   `globalJobQueue.run()` is up to you; both are accepted.
   Net effect, and what the check measures: after `quit()` returns, a started worker finishes within milliseconds - the
   engine can join it before it is destroyed.
3. Everything else is unchanged: the job queue, `startAndWaitForJobs()`, the static `workerThreads` list,
   `~AudioEngine()`, `Mixer`, `AudioDevice`, `ProjectRenderer`, `RenderManager` and `main.cpp`. No `terminate()`, no
   new wait time-outs, no longer `wait( 500 )` - the join has to work because the worker was woken, not because it was
   given more time.
4. The new test (`AudioEngineTeardownTest`) drives the real class, with no engine (see the pitfall above): every worker
   is created as `new AudioEngineWorkerThread(nullptr)`, and the test calls `start()`, `quit()`, `wait(` and checks
   `isRunning()`. A worker that did not join must NOT be deleted (deleting a running `QThread` aborts the test binary,
   which would hide the assertion that failed) - leave it running instead. It covers at least:
   - a worker that is waiting for jobs is woken by `quit()` (`wait( 2000 )` succeeds, `isRunning()` is false);
   - six workers started together are each woken by their own `quit()` (quit them in reverse order);
   - a worker quit BEFORE `start()` still leaves `run()` without waiting.
   It must fail when `quit()` does not wake anybody (acceptance criterion 2) - that is the point of the test.

## Acceptance criteria
- [ ] `AudioEngineTeardownTest` passes: `quit()` on a worker that is waiting for jobs lets `wait( 2000 )` succeed, all
      six workers of the multi-worker case join, and a worker quit before `start()` finishes. Paste the test output.
- [ ] The same test fails on the unmodified `AudioEngineWorkerThread.cpp` (restore the two functions, rebuild the test,
      paste the failing output) - that is the bug being fixed, and it fails because `quit()` leaves the worker running.
- [ ] Nothing regressed: `lmms render data/projects/demos/Ashore.mmpz -f wav -o out.wav` still exits 0 (run it 5 times,
      paste the exit codes) and the demo render is a normal 16-bit WAV. No run of LMMS or of the new test may print
      `QThread: Destroyed while thread is still running`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `AudioEngineTeardownTest`.

## Out of scope - do NOT touch
- Everything except the 4 files above. In particular `src/core/AudioEngine.cpp` (its `quit()`/`wait( 500 )` sequence is
  already correct once the workers can be woken), `src/core/Mixer.cpp`, `src/core/audio/*`, `src/core/ProjectRenderer.cpp`,
  `src/core/RenderManager.cpp`, `src/core/main.cpp`, the GUI.
- No change to the job queue, its `ThreadableJob`s, `AudioEngine`'s worker count, thread priorities or the check
  helpers; no new dependency.

## Git
- Branch `wp-1009-worker-join` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1009: AudioEngineWorkerThread::quit() wakes its worker - join before teardown`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1009-lmms-render-intermittent-abort.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1009-worker-join` from the integration base HEAD (`4440d132d`). Not pushed, not merged.

### What changed (4 source files + this task file, nothing else)
`git show --stat` of the package commit:

```
 include/AudioEngineWorkerThread.h          |  2 ++
 src/core/AudioEngineWorkerThread.cpp       | 19 +++++++++++++++----
 tests/CMakeLists.txt                       |  1 +
 tests/src/core/AudioEngineTeardownTest.cpp | 105 +++++++++++++++++++++++++++++
```

- `include/AudioEngineWorkerThread.h`: `#include <QMutex>` before `#include <QThread>`, and `QMutex m_waitMutex;`
  directly after `volatile bool m_quit;` - 2 added lines, nothing else.
- `src/core/AudioEngineWorkerThread.cpp`: `quit()` only (15 added / 4 removed lines in total for both functions) -
  `m_quit = true; resetJobQueue();` then, inside a `QMutexLocker locker( &m_waitMutex )` scope,
  `queueReadyWaitCond->wakeAll();`. `run()` waits on the member: no `QMutex` local to `run()` anymore, `m_waitMutex`
  is locked once before the loop, so the quit flag is checked with the mutex held and before `wait()` is entered,
  `disableDenormals()` stays first, `globalJobQueue.run()` runs after every wake-up, `wait()` has no time-out.
- `tests/src/core/AudioEngineTeardownTest.cpp` (new): QtTest `AudioEngineTeardownTest`, `QTEST_GUILESS_MAIN`, no
  engine started (per the pitfall), workers created as `new AudioEngineWorkerThread(nullptr)`; a worker that did not
  join is left running instead of deleted.
- `tests/CMakeLists.txt`: one line `	src/core/AudioEngineTeardownTest.cpp` directly after
  `	src/core/AudioBufferTest.cpp`.

### 1. AudioEngineTeardownTest passes

`tests/AudioEngineTeardownTest -v2` (informational lines trimmed to the assertions):

```
********* Start testing of AudioEngineTeardownTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : AudioEngineTeardownTest::initTestCase()
INFO   : AudioEngineTeardownTest::testQuitWakesWaitingWorker() QVERIFY(worker->isRunning())
INFO   : AudioEngineTeardownTest::testQuitWakesWaitingWorker() QVERIFY(worker->wait(2000))
INFO   : AudioEngineTeardownTest::testQuitWakesWaitingWorker() QVERIFY(!worker->isRunning())
PASS   : AudioEngineTeardownTest::testQuitWakesWaitingWorker()
INFO   : AudioEngineTeardownTest::testQuitWakesAllWorkers() QVERIFY(worker->isRunning())   [x6]
INFO   : AudioEngineTeardownTest::testQuitWakesAllWorkers() QVERIFY(workers[i]->wait(2000)) [x6]
INFO   : AudioEngineTeardownTest::testQuitWakesAllWorkers() QVERIFY(!workers[i]->isRunning()) [x6]
PASS   : AudioEngineTeardownTest::testQuitWakesAllWorkers()
INFO   : AudioEngineTeardownTest::testQuitBeforeStart() QVERIFY(worker->wait(2000))
INFO   : AudioEngineTeardownTest::testQuitBeforeStart() QVERIFY(!worker->isRunning())
PASS   : AudioEngineTeardownTest::testQuitBeforeStart()
PASS   : AudioEngineTeardownTest::cleanupTestCase()
Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted, 603ms
********* Finished testing of AudioEngineTeardownTest *********
exit=0
```

All six workers of the multi-worker case joined (6 x `wait(2000)` true, `isRunning()` false), and the worker quit
before `start()` finished.

### 2. The same test fails on the unmodified AudioEngineWorkerThread.cpp

Reproduced 100 % (ran the binary twice, same result). Only `quit()` and `run()` were restored to the HEAD versions
(`git show HEAD:src/core/AudioEngineWorkerThread.cpp`), header and test untouched, test rebuilt with
`lz_build.sh "$PWD" --out <build dir> --target AudioEngineTeardownTest`:

```
--- restored (buggy) quit()/run() ---
void AudioEngineWorkerThread::quit()
{
	m_quit = true;
	resetJobQueue();
}
void AudioEngineWorkerThread::run() noexcept LMMS_NONBLOCKING
{
	disableDenormals();

	QMutex m;
	while( m_quit == false )
	{
		m.lock();
		queueReadyWaitCond->wait( &m );
		globalJobQueue.run();
		m.unlock();
	}
}
```

```
********* Start testing of AudioEngineTeardownTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : AudioEngineTeardownTest::initTestCase()
FAIL!  : AudioEngineTeardownTest::testQuitWakesWaitingWorker() 'worker->wait(2000)' returned FALSE. ()
FAIL!  : AudioEngineTeardownTest::testQuitWakesAllWorkers() 'workers[i]->wait(2000)' returned FALSE. ()
PASS   : AudioEngineTeardownTest::testQuitBeforeStart()
PASS   : AudioEngineTeardownTest::cleanupTestCase()
Totals: 3 passed, 2 failed, 0 skipped, 0 blacklisted, 4604ms
********* Finished testing of AudioEngineTeardownTest *********
exit=2
--- QThread destroyed message? ---
0
```

So `quit()` leaves the worker running: exactly the race that makes `~AudioEngineWorkerThread()` (a child `QThread`
destructor) abort a headless render. `testQuitBeforeStart()` also passes on the old code - the old loop checked
`m_quit` at the top - so that case is a regression guard, not the bug; the two wake-up cases carry criterion 2.
The fix was restored afterwards and the suite was rebuilt and re-run (see 4).

### 3. Nothing regressed in a headless render

```
$ for i in 1 2 3 4 5; do $B/lmms render data/projects/demos/Ashore.mmpz -f wav -o $OUT/out$i.wav > $OUT/render$i.log 2>&1; echo "run $i: exit=$?"; done
run 1: exit=0
run 2: exit=0
run 3: exit=0
run 4: exit=0
run 5: exit=0
--- QThread abort messages across all runs ---
/home/shubhankar_dgx/qwen-scratch/tmp_wp1009/render1.log:0
/home/shubhankar_dgx/qwen-scratch/tmp_wp1009/render3.log:0
/home/shubhankar_dgx/qwen-scratch/tmp_wp1009/render5.log:0
/home/shubhankar_dgx/qwen-scratch/tmp_wp1009/render4.log:0
/home/shubhankar_dgx/qwen-scratch/tmp_wp1009/render2.log:0
--- last lines of run 5 ---
Loading project...
Done
```

The output is a normal 16-bit PCM WAV (unchanged from before the fix):

```
  Stream #0:0: Audio: pcm_s16le ([1][0][0][0] / 0x0001), 44100 Hz, 2 channels, s16, 1411 kb/s
codec_name=pcm_s16le
sample_fmt=s16
sample_rate=44100
channels=2
duration=126.856417
```

No run of `lmms` and no run of `AudioEngineTeardownTest` (fixed or buggy build) printed
`QThread: Destroyed while thread is still running` - `grep -c` over the render logs and the test output: 0.

### 4. Build warning-free, every unit test passes

`B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)` with
`QT_QPA_PLATFORM=offscreen`, re-run after the fix was restored:

```
12/13 Test  #1: AiDataTest .......................   Passed    0.57 sec
13/13 Test  #4: AudioEngineTeardownTest ..........   Passed    0.63 sec

100% tests passed, 0 tests failed out of 13

Total Test time (real) =   0.63 sec
```

Warning-free: `grep -c "warning:" $B/lz_build.log` -> `0`, `grep -c "error:"` -> `0`. (A case-insensitive grep finds
only two pre-existing lrelease locale messages, `Warning: dropping duplicate messages in
'data/locale/bs.qm'` / `'data/locale/sr.qm'`, present on the untouched tree too.) A second full `ctest` run in the
build dir: `100% tests passed, 0 tests failed out of 13`, all 13 including the new one.

### Scope / notes
- `~AudioEngine()`'s `quit()` + `startAndWaitForJobs()` + `wait( 500 )` sequence is untouched, no `terminate()`, no new
  or longer time-outs; the join works because the worker is woken.
- No deadlock introduced: `run()` holds `m_waitMutex` across `globalJobQueue.run()` (as the old code did across its
  own local mutex), and `quit()` sets `m_quit` before taking the mutex, so a worker that is inside a job run always
  leaves the loop and unlocks.
- PROPOSE (out of scope here, in the loop's check library, not this repo): `render_ok_quiet` can stop retrying
  exit-134 renders once this package is integrated - the abort it papers over is fixed.
