---
id: WP-1038
title: Mixer::createChannel() holds the audio engine's change lock from before the push_back until the channel is set up
phase: B
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [src/core/Mixer.cpp, tests/src/core/MixerCreateChannelTest.cpp, tests/CMakeLists.txt, TASKS/WP-1038-mixer-createchannel-change-channel.md]
---

## Context - why this exists
Verified crash, found 2026-12-01: a test binary that creates a mixer channel died with signal 11 in 1 of 80 runs.
Under gdb the crashed thread was `AudioDummy` inside `AudioBuffer::silenceAllChannels`, called from
`Mixer::prepareMasterMix`, reading a channel pointer out of **already freed vector memory**, while the main thread
was in `Mixer::createChannel`.

The reason is visible in the code. `AudioEngine::renderNextPeriod()` takes the engine's change lock for the whole
audio period (`const auto lock = std::lock_guard{m_changeMutex};`, `src/core/AudioEngine.cpp:322`; the dummy device
calls it in a loop of its own - `AudioDummy::run()`, `include/AudioDummy.h`) and inside that period the engine walks
`m_mixerChannels`. `Mixer::deleteChannel()` (`src/core/Mixer.cpp:336`/`:421`), `Mixer::createRoute()`
(`:523`/`:534`) and `Mixer::deleteChannelSend()` (`:561`/`:578`) all wait for that lock with
`requestChangeInModel()`/`doneChangeInModel()`. **`Mixer::createChannel()` (`src/core/Mixer.cpp:262`) does not** - and
it calls `m_mixerChannels.push_back()`, which can reallocate the vector and free the storage the audio thread is
reading. So every caller of `createChannel()` races the audio thread: the mixer's *add channel* button,
`addStemTracks()` ("Split stems" in a running LMMS), and loading a project (`loadSettings()` →
`allocateChannelsTo()` → `createChannel()`).

This package is the minimal upstream-style fix: hold the change lock over the whole of `createChannel()`. Nothing
else changes, and no behaviour, return value or signal changes.

Existing code this package reuses (read it first, do not reimplement it):
`Mixer::createChannel()`, `Mixer::clearChannel()`, `Mixer::createRoute()`, `Mixer::deleteChannel()`,
`Mixer::clear()`, `Mixer::allocateChannelsTo()`, `Mixer::loadSettings()` and `Mixer::moveChannelLeft()` in
`src/core/Mixer.cpp`; `AudioEngine::requestChangeInModel()` / `AudioEngine::doneChangeInModel()` /
`AudioEngine::requestChangesGuard()` and its `AudioEngine::RequestChangesGuard` in `include/AudioEngine.h`
(`m_changeMutex` is a `std::recursive_mutex`, `include/AudioEngine.h:415`); the engine set-up of
`tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in `initTestCase`, `Engine::destroy()` in
`cleanupTestCase`).

## Spec - normative (this task file is the contract)

### 1. Files - these three, and only these three
- `src/core/Mixer.cpp` - rule 2, a handful of lines inside `createChannel()`.
- `tests/src/core/MixerCreateChannelTest.cpp` (new) - QtTest class `MixerCreateChannelTest`,
  `QTEST_GUILESS_MAIN(MixerCreateChannelTest)`, rule 5.
- `tests/CMakeLists.txt` - ONE added line `	src/core/MixerCreateChannelTest.cpp` inside `set(LMMS_TESTS ...)`, at its
  sorted position (`src/core/M…` after `src/core/MidiFileReaderTest.cpp`, before `src/core/ProjectDiffTest.cpp`); the
  list stays sorted and your line appears exactly once.
**No** other file: not one line of `include/Mixer.h`, `include/AudioEngine.h`, `src/core/Engine.cpp`,
`src/core/AudioEngine.cpp` or any other source; no other new test; no new dependency.
(+ `TASKS/WP-1038-mixer-createchannel-change-channel.md` with the Handoff report filled.)

### 2. The change: `createChannel()` holds the change lock
In `Mixer::createChannel()`, the first statement of the function body takes the audio engine's change lock through
the RAII helper that exists for exactly this:

    const auto changeGuard = Engine::audioEngine()->requestChangesGuard();

Normative, and each of these is checked:
- the guard is taken **before** `m_mixerChannels.push_back(` - not after it, not around it only;
- the declaration stands at the **top level of the function body** (not inside a nested `{ … }` block), so the lock
  is only given back when `createChannel()` returns - i.e. the whole set-up (`clearChannel( index )`, the send to
  master and the solo handling) happens under the lock;
- there is **no** hand-written `Engine::audioEngine()->doneChangeInModel()` inside `createChannel()`: the guard's
  destructor unlocks, also on an early return;
- nothing else in `createChannel()` changes - not the order of its statements, not what it returns.

Why the recursion is harmless: `clearChannel()` calls `deleteChannelSend()` and `createChannelSend()` →
`createRoute()`, which call `requestChangeInModel()`/`doneChangeInModel()` again on the **same** thread; the lock is
recursive (`std::recursive_mutex`, `include/AudioEngine.h:415`), so they simply nest.

`createChannel()` must not gain a new crash: if you take the guard through `Engine::audioEngine()`, keep it safe when
that pointer is null - the default `AudioEngine::RequestChangesGuard{}` does nothing. Measured in this tree a null
engine can never be reached by a live `Mixer` (rule 3), so write nothing else for that case.

### 3. The other places that touch `m_mixerChannels` / `m_mixerRoutes`: **not one line changes**
Each was looked at; this is why it is safe or already covered. Do not add locking to any of them - that is out of
scope and this WP is checked for keeping them byte for byte.
- `Mixer::Mixer()` (constructor, `src/core/Mixer.cpp:234`) calls `createChannel()` for master → covered by the new
  guard. Note on "the engine may not exist yet": in this tree it always does - `Engine::init()` creates
  `s_audioEngine` (`src/core/Engine.cpp:70`) before `s_mixer` (`src/core/Engine.cpp:72`), and `MixerChannel`'s own
  constructor already dereferences `Engine::audioEngine()` (`src/core/Mixer.cpp:69`). So no test can reach a `Mixer`
  without an engine; do not crash if it happens (rule 2) and do not restructure anything for it.
- `~Mixer()` (`:246`): pops the vector. Safe - it only runs after the engine was stopped: `Engine::destroy()` calls
  `s_audioEngine->stopProcessing()` (`src/core/Engine.cpp:98`) before deleting the mixer (`:106`).
- `deleteChannel()` (`:333`): already holds the lock over everything (`:336` → `:421`).
- `createRoute()` (`:517`) and `deleteChannelSend( MixerRoute* )` (`:559`): already hold it (`:523`→`:534`,
  `:561`→`:578`); they only nest inside the new guard.
- `clearChannel()` (`:760`): never touches the two vectors itself; everything route-related goes through
  `deleteChannelSend()`/`createChannelSend()`, which hold the lock.
- `clear()` (`:748`): only `deleteChannel(1)` in a loop (locked) plus `clearChannel(0)`.
- `allocateChannelsTo()` (`:824`): its only way into the vector is `createChannel()` (now locked) and
  `deleteChannelSend()` (locked).
- `loadSettings()` (`:837`): `clear()` + `allocateChannelsTo()` + writes to channels that already exist.
- `moveChannelLeft()` (`:426`) / `moveChannelRight()` (`:487`): `qSwap()` of two elements already in the vector - it
  never inserts or erases, so the vector's storage is never reallocated and no memory the audio thread reads is ever
  freed; the crash in the report needs freed vector memory. Whether that swap is atomic w.r.t. the audio thread is a
  separate upstream question, **not** part of this package.
- `saveSettings()`, `mixToChannel()`, `prepareMasterMix()`, `masterMix()`, `activateSolo()`, `deactivateSolo()`,
  `toggledSolo()`, `validateChannelName()`, `isChannelInUse()`: read only.
- Never call `createChannel()` from the audio render thread: `requestChangeInModel()` and `doneChangeInModel()`
  return immediately on a thread that is rendering (`static thread_local bool s_renderingThread`,
  `src/core/AudioEngine.cpp:67`, the two checks at `:567` and `:573`), so the guard would be taken for nothing and
  protect nothing.

### 4. Behaviour that must not change
`createChannel()` and the functions of rule 3 keep exactly the behaviour they have on the base - verified in this
tree, and all of it is asserted by the hidden probes:
- the return value is the index the new channel got, i.e. the number of channels **before** the call; two calls in a
  row give two consecutive indices;
- the new channel keeps `clearChannel()`'s defaults: `index()` == its index, name `Channel %1` (with that index),
  exactly one send - to channel 0 (master) with amount `1.0` - no receives, volume `1.0`, not muted, not soloed, no
  colour;
- the solo handling at the end stays: with a soloed channel, a channel created afterwards starts muted and its
  `m_muteBeforeSolo` records the mute state it had before that;
- the lock is given back when `createChannel()` returns: afterwards another thread can take the change lock again,
  and it can hold it again while a further `createChannel()` waits for it;
- `deleteChannel()` still drops one channel, renumbers the ones after it and renames a channel that still carries
  its default `Channel %1` name to its new index (a channel with a name the user gave it keeps that name); its send
  to master survives;
- `clear()` leaves exactly one channel - `Master`, with no sends and no receives - and `createChannel()` after
  `clear()` returns 1 with the defaults above;
- `moveChannelLeft()` / `moveChannelRight()` still swap two channels and update both `index()` values, and master
  (index 0) and index 1 still cannot be moved left;
- loading a project still builds the same mixer: `lmms resave data/projects/demos/Ashore.mmpz out.mmp` writes 15
  `mixerchannel` elements, including the one named `Kick` (measured on the base).

### 5. The test - deterministic, no stress loops
`tests/src/core/MixerCreateChannelTest.cpp`: `Engine::init(true)` in `initTestCase`, `Engine::destroy()` in
`cleanupTestCase`, and exactly these four slots with these names:
- `createchannel_waits_while_another_thread_holds_the_change_lock` - a helper `std::thread` calls
  `Engine::audioEngine()->requestChangeInModel()` and holds the lock; a second `std::thread` calls
  `Engine::mixer()->createChannel()`. While the helper holds the lock - for one stated wait of at least 300 ms,
  polling every few ms - `numChannels()` must still be what it was and the call must not have returned. Then the
  helper calls `Engine::audioEngine()->doneChangeInModel()`; the call must finish within a stated 5000 ms, return
  the index the channel got, `numChannels()` be one more, and the new channel have the defaults of rule 4. No loop
  over rounds, no repeated attempts: one call, one wait.
- `createchannel_does_not_deadlock_when_the_caller_holds_the_change_lock` - the **same** thread takes
  `requestChangeInModel()`, calls `createChannel()` (which guards again, and `clearChannel()`/`createRoute()` guard a
  third time - the lock is recursive), and calls `doneChangeInModel()`: it must return, with the same index and
  defaults as above.
- `the_added_channel_and_its_default_setup_are_unchanged` - two `createChannel()` calls in a row: the two returned
  indices, the channel count, and rule 4's defaults on both channels.
- `a_channel_created_while_another_one_is_soloed_is_still_muted` - solo a channel, `toggledSolo()`, create one: it
  starts muted; undo the solo (`m_soloModel` back to false, `toggledSolo()`) and it is unmuted again, so the other
  slots start from a clean mixer.
Do not call anything on a render thread, do not start a second audio engine, do not sleep unboundedly: bound every
wait (the ones above) and `join()` your threads.

## Acceptance criteria
Every one checked, with the commands and their output in the handoff report.
1. `B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B")` succeeds, its log
   `"$B/lz_build.log"` has **0 `warning:` lines**, and
   `cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8` reports 100 % passed -
   including `MixerCreateChannelTest` with the four slots.
2. `git diff --name-only` shows exactly the three files of rule 1 (plus your task file); `include/Mixer.h`,
   `include/AudioEngine.h`, `src/core/AudioEngine.cpp` and `src/core/Engine.cpp` are untouched.
3. In `createChannel()` the guard `Engine::audioEngine()->requestChangesGuard()` is the first statement, before
   `m_mixerChannels.push_back(`, at the top level of the body, and `createChannel()` contains no
   `doneChangeInModel()`; the change in `src/core/Mixer.cpp` is a handful of lines and **no line outside
   `createChannel()`** differs from the base (paste `git diff` for that file).
4. The new slot `createchannel_waits_while_another_thread_holds_the_change_lock` proves the blocking (paste its
   QtTest output) - and the same binary's other slots prove the recursion, the defaults and the solo handling.
5. A project still loads with its mixer: `QT_QPA_PLATFORM=offscreen lmms resave
   data/projects/demos/Ashore.mmpz /tmp/ashore.mmp` exits 0 and `grep -c '<mixerchannel' /tmp/ashore.mmp` is 15, with
   one channel named `Kick`; the demo still renders (`lmms render … -f wav`).
6. `createChannel()` was never called from a render thread anywhere in the new test, and no other thread is left
   running: the test binary exits on its own.

## Out of scope - do NOT touch
- Any lock, guard or reordering outside `Mixer::createChannel()` - rule 3 lists why nothing else needs it. No change
  to `moveChannelLeft()`/`moveChannelRight()`, `~Mixer()`, the constructor, `clearChannel()`, `clear()`,
  `deleteChannel()`, `createRoute()`, `deleteChannelSend()`, `allocateChannelsTo()`, `loadSettings()`.
- No change to `AudioEngine`, `RequestChangesGuard`, `Engine::init()`/`destroy()`, the audio devices or the render
  thread; no new mutex, no read-write lock, no copy-on-write channel vector, no atomic size.
- No timing/stress test: no repeated rounds, no random sleeps, no "run it 80 times and hope it crashes" - the fix
  is proven by the deterministic blocking test of rule 5.
- The mixer GUI (`src/gui/Mixer*`, `MixerView`, `MixerChannelView`), `addStemTracks()` and its callers, stem
  splitting, project XML format, effect chains, solo semantics.
- Any behaviour, return value or signal of `createChannel()` or of the functions of rule 3.

## Git
- Branch `wp-1038-mixer-createchannel-change-lock` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1038: createChannel - hold the audio engine change lock over the whole channel set-up`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1038-mixer-createchannel-change-channel.md` with
  the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Status: done. All acceptance criteria checked below with the commands and their real output.
Branch `wp-1038-mixer-createchannel-change-lock` from HEAD `f157bd4b1`. Not pushed, not merged.

The change is exactly rule 2: one guard at the top of `Mixer::createChannel()` (plus a comment),
one new test file, one added line in `tests/CMakeLists.txt`. Nothing else touched, no behaviour
changed.

### 1. Build, warning-free, all unit tests pass

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B")
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1038-mixer-createchannel-change-channel/build/lzb.43muhM
```
(`lz_build.sh ... --test` configures, builds and runs the unit tests itself; exit code 0.)

```
$ grep -c "warning:" "$B/lz_build.log"
0
```

```
$ cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8 | tail
28/35 Test  #5: AudioAnalysisTest ................   Passed    0.55 sec
29/35 Test #18: MathTest .........................   Passed    0.02 sec
30/35 Test #17: Loudness1770Test .................   Passed    0.15 sec
31/35 Test #28: StemBundleTest ...................   Passed    0.03 sec
32/35 Test  #4: ArrayVectorTest ..................   Passed    0.03 sec
33/35 Test #23: ProjectVersionTest ...............   Passed    0.02 sec
34/35 Test #32: StemSplitJobTest .................   Passed   15.37 sec
35/35 Test  #3: AiSidecarClientTest ..............   Passed   15.94 sec

100% tests passed, 0 tests failed out of 35

Total Test time (real) =  15.94 sec
```
35 tests = the 34 of the base plus `MixerCreateChannelTest` (ctest id 20, `Passed`).
The suite was run 3 more times in a row under the same `-j 8` load: `100% tests passed,
0 tests failed out of 35` each time (see the flake note at the end for why this mattered).

### 2. Exactly the files of rule 1

```
$ git diff --name-only HEAD
TASKS/WP-1038-mixer-createchannel-change-channel.md
src/core/Mixer.cpp
tests/CMakeLists.txt
tests/src/core/MixerCreateChannelTest.cpp
```
`include/Mixer.h`, `include/AudioEngine.h`, `src/core/AudioEngine.cpp` and `src/core/Engine.cpp`
do not appear - untouched. `tests/CMakeLists.txt` gained one line at its sorted position:

```
$ git diff tests/CMakeLists.txt
@@ -23,6 +23,7 @@ set(LMMS_TESTS
 	src/core/MathTest.cpp
 	src/core/MidiFileReaderTest.cpp
+	src/core/MixerCreateChannelTest.cpp
 	src/core/ProjectDiffTest.cpp
```

### 3. The guard in `createChannel()`, nothing else in `src/core/Mixer.cpp`

```
$ git diff src/core/Mixer.cpp
diff --git a/src/core/Mixer.cpp b/src/core/Mixer.cpp
index ad060d9d6..8511defe0 100644
--- a/src/core/Mixer.cpp
+++ b/src/core/Mixer.cpp
@@ -261,6 +261,12 @@ Mixer::~Mixer()
 
 int Mixer::createChannel()
 {
+	// channel creation is performed between mixer rounds: the push_back() below can
+	// reallocate m_mixerChannels, whose contents the audio thread reads during a
+	// period. Hold the engine's change lock over the whole set-up - it is recursive,
+	// so the guards of clearChannel()/createRoute()/deleteChannelSend() just nest.
+	const auto changeGuard = Engine::audioEngine()->requestChangesGuard();
+
 	const int index = m_mixerChannels.size();
 	// create new channel
 	m_mixerChannels.push_back( new MixerChannel( index, this ) );
```
6 added lines, all inside `createChannel()`, no other hunk in the file. The guard is the first
statement of the body, at the top level of the body (before `m_mixerChannels.push_back(`, so
`clearChannel( index )`, the send to master and the solo handling all run under it), it unlocks
through its destructor, and `createChannel()` contains no `doneChangeInModel()`
(`grep -n "doneChangeInModel" src/core/Mixer.cpp` has exactly three hits, at lines 427, 540 and 584
- inside `deleteChannel()`, `createRoute()` and `deleteChannelSend()`, all base code, none inside
`createChannel()`).

### 4. The new test - the four slots, and the blocking proof

```
$ QT_QPA_PLATFORM=offscreen ./MixerCreateChannelTest
********* Start testing of MixerCreateChannelTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : MixerCreateChannelTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : MixerCreateChannelTest::initTestCase()
PASS   : MixerCreateChannelTest::createchannel_waits_while_another_thread_holds_the_change_lock()
PASS   : MixerCreateChannelTest::createchannel_does_not_deadlock_when_the_caller_holds_the_change_lock()
PASS   : MixerCreateChannelTest::the_added_channel_and_its_default_setup_are_unchanged()
PASS   : MixerCreateChannelTest::a_channel_created_while_another_one_is_soloed_is_still_muted()
PASS   : MixerCreateChannelTest::cleanupTestCase()
Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 1021ms
********* Finished testing of MixerCreateChannelTest *********
EXIT=0
```

The blocking slot alone, verbose (`-v2`), abridged by me: the poll loop's two checks
(`...MixerCreateChannelTest.cpp(171)` = the call has not returned, `(172)` = the channel count has
not grown) are printed once per poll - 72 to 78 times per run over the 400 ms wait, every 5 ms -
so every poll saw the call still blocked. The rest is verbatim:

```
INFO   : ...createchannel_waits_while_another_thread_holds_the_change_lock() QVERIFY(helperHoldsTheLock.load())
   Loc: [../../../tests/src/core/MixerCreateChannelTest.cpp(155)]
INFO   : ... QVERIFY(!callReturned.load())            Loc: [...(171)]   (once per poll)
INFO   : ... QVERIFY(Engine::mixer()->numChannels() == channelsBefore)   Loc: [...(172)]   (once per poll)
INFO   : ... QVERIFY(callReturned.load())            Loc: [...(180)]
INFO   : ... QVERIFY(returnedIndex == static_cast<int>(channelsBefore))  Loc: [...(183)]
INFO   : ... QVERIFY(channel->m_name == QString("Channel %1").arg(index))          Loc: [...(52)]
INFO   : ... QVERIFY(channel->m_sends.size() == 1)                                  Loc: [...(53)]
INFO   : ... QVERIFY(channel->m_sends[0]->receiver() == Engine::mixer()->mixerChannel(0))  Loc: [...(59)]
INFO   : ... QVERIFY(channel->m_sends[0]->amount()->value() == 1.0f)                Loc: [...(60)]
INFO   : ... QVERIFY(channel->m_receives.empty())                                   Loc: [...(61)]
INFO   : ... QVERIFY(channel->m_volumeModel.value() == 1.0f)                        Loc: [...(63)]
INFO   : ... QVERIFY(!channel->color().has_value())                                 Loc: [...(66)]
INFO   : ... QVERIFY(lockIsFreeAgain.load())          Loc: [...(198)]
PASS   : MixerCreateChannelTest::createchannel_waits_while_another_thread_holds_the_change_lock()
```

The same test binary **fails without the fix**, which is what makes the slot a proof and not a
tautology. With `src/core/Mixer.cpp` reverted to the base and everything else identical
(`git stash push src/core/Mixer.cpp`, rebuild into the same dir with `--out "$B"`):

```
$ QT_QPA_PLATFORM=offscreen ./MixerCreateChannelTest        # base, no guard - 3 runs, same result
PASS   : MixerCreateChannelTest::initTestCase()
FAIL!  : MixerCreateChannelTest::createchannel_waits_while_another_thread_holds_the_change_lock()
         'Engine::mixer()->numChannels() == channelsBefore' returned FALSE. ()
   Loc: [../../../tests/src/core/MixerCreateChannelTest.cpp(172)]
PASS   : MixerCreateChannelTest::createchannel_does_not_deadlock_when_the_caller_holds_the_change_lock()
PASS   : MixerCreateChannelTest::the_added_channel_and_its_default_setup_are_unchanged()
PASS   : MixerCreateChannelTest::a_channel_created_while_another_one_is_soloed_is_still_muted()
Totals: 5 passed, 1 failed, 0 skipped, 0 blacklisted, 5463ms
```
The channel is already in the vector while another thread holds the change lock - i.e. on the base
`createChannel()` ignores that lock. The guard was then restored and the build above is the one
with the fix.

### 5. A project still loads with its mixer, the demo still renders

```
$ QT_QPA_PLATFORM=offscreen "$B/lmms" resave data/projects/demos/Ashore.mmpz /tmp/ashore.mmp
Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
Saved /tmp/ashore.mmp
RESAVE_EXIT=0
$ grep -c '<mixerchannel' /tmp/ashore.mmp
15
$ grep -o 'name="Kick"' /tmp/ashore.mmp | head -3
name="Kick"
$ QT_QPA_PLATFORM=offscreen "$B/lmms" render data/projects/demos/Ashore.mmpz -f wav -o /tmp/ashore.wav
… (one line of render progress, 4% … 98%) …
PERFLOG |       Project Render | 10.29user, 12.00system 8.07elapsed
Loading project...
Done
RENDER_EXIT=0
$ ls -l /tmp/ashore.wav
-rw-rw-r-- 1 shubhankar_dgx shubhankar_dgx 22377560 Dec  1 18:04 /tmp/ashore.wav
```

### 6. No render-thread call, no thread left running

`createChannel()` is called in the test only from the main test thread and from one plain
`std::thread` (`s_renderingThread` is never true for either; nothing here renders audio, and no
second audio engine is started). Every thread the test starts is `join()`ed, and every wait is
bounded (helper holds the lock at most 5000 ms, `QTRY_..._WITH_TIMEOUT` 5000 ms, poll wait 400 ms).
The binary exits by itself: `EXIT=0` above, no ctest timeout in any of the 4+ suite runs and the 40
direct runs.

### Notes for the reviewer
- The test prints three `QWARN ... QObject: Cannot create children for a parent that is in a
  different thread` lines in the blocking slot. They come from rule 5 itself - the mandated helper
  thread calls `createChannel()`, which builds `MixerChannel`'s models with the `Mixer` (main
  thread) as parent. QtTest counts warnings but does not fail on them (default max warnings), and
  ctest reports the test `Passed`. Not fixable inside this package's scope.
- Flake found and fixed during this package, in the test (not in the product code): the first
  version started the lock helper and the caller at the same time, so the caller sometimes won the
  recursive mutex first and the slot failed ~3/30 runs (and, because `QVERIFY` returns from the test
  function, the two joinable `std::thread`s then hit `std::terminate` - a "Subprocess aborted"
  under ctest). The slot now starts the caller only after `helperHoldsTheLock` is observed, and a
  small `Joiner` RAII helper joins every thread even on a failed verify. Measured after that:
  0 failures in 40 direct runs and 4 clean full-suite runs with `-j 8`.
- `PROPOSE:` (out of scope here, not changed): `Mixer::moveChannelLeft()`/`moveChannelRight()`
  `qSwap()` two elements of `m_mixerChannels` without the change lock. The task file's rule 3 says
  this cannot free memory the audio thread reads, so it is not this crash, but whether the swap is
  atomic w.r.t. the render thread looks like a separate upstream question worth its own package.
