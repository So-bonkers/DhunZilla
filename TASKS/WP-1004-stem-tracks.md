---
id: WP-1004
title: addStemTracks() - add a stem bundle to a song as named sample tracks on their own mixer channels
phase: A
status: ready
depends_on: [WP-1003]
estimate_agent_hours: 0.75
human_review: none
touches: [include/StemImport.h, src/core/StemImport.cpp, src/core/CMakeLists.txt, tests/src/core/StemImportTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
The DhunZilla AI sidecar splits a song into stems (`stems.json` + one WAV per stem). `loadStemBundle()`
(`include/StemBundle.h`, already on `main`) reads and validates that file. This package adds the next step: put the
stems into an LMMS song, one sample track per stem, each on its own mixer channel, so the user can mix them. A later
package adds the `lmms importstems` command and the GUI action on top of this function. No CLI, no GUI here.
Existing code this package reuses (read it first, do not reimplement it): `Track::create` (`include/Track.h`),
`SampleTrack` (`include/SampleTrack.h`, `src/tracks/SampleTrack.cpp`), `SampleClip::setSampleFile`
(`src/core/SampleClip.cpp`), `Mixer::createChannel` / `Mixer::mixerChannel` (`include/Mixer.h`); the test set-up of
`tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in `initTestCase`, `Engine::destroy()` in
`cleanupTestCase`).

Pitfall (verified): `SampleTrack`'s mixer-channel model gets its range `0..numChannels-1` when the track is
CONSTRUCTED, and without the GUI nothing widens it later. A channel created after the track is out of range, and
`setValue(channel)` silently clamps to 0 (master). Either create the channel before the track, or call
`mixerChannelModel()->setRange(0, mixer->numChannels() - 1, 1)` before `setValue`.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/StemImport.h` (new) - the function below, in `namespace lmms`, include guard `LMMS_STEM_IMPORT_H`, GPL
  header like `include/StemBundle.h`. Forward-declare `class Song;` and `struct StemBundle;`; include
  `"lmms_export.h"`.
- `src/core/StemImport.cpp` (new) - the implementation.
- `src/core/CMakeLists.txt` - ONE added line `	core/StemImport.cpp` directly after the line `	core/StemBundle.cpp`.
- `tests/src/core/StemImportTest.cpp` (new) - QtTest class `StemImportTest`, `QTEST_GUILESS_MAIN(StemImportTest)`;
  WAV fixtures written into a `QTemporaryDir` (never fixed paths; a tiny 16-bit PCM WAV writer in the test is fine).
- `tests/CMakeLists.txt` - ONE added line `	src/core/StemImportTest.cpp` directly after `	src/core/StemBundleTest.cpp`.
(+ `TASKS/WP-1004-stem-tracks.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {
class Song;
struct StemBundle;
LMMS_EXPORT int addStemTracks(const StemBundle& bundle, Song* song);
}
```
Behaviour (needs an initialized engine; `bundle` is used as given, it is NOT re-validated or re-sorted):
For each entry of `bundle.stems`, in vector order, append to `song` (after its existing tracks):
1. a NEW mixer channel (`Engine::mixer()->createChannel()`) whose `m_name` is the stem's `name`. It keeps
   `createChannel`'s default routing: exactly one send, to master (channel 0), amount 1.0. Volume, mute, solo unchanged.
2. a NEW sample track (`Track::Type::Sample`) named the stem's `name`, whose mixer-channel model value is that new
   channel's index.
3. on that track exactly ONE sample clip, at position 0, loaded with `setSampleFile(<stem filePath>)`; the clip keeps
   auto-resize, so its length is the sample's length (`length() == sampleLength()`).
Returns the number of tracks added (`bundle.stems.size()`; `0` for an empty bundle, which adds nothing at all).
Existing tracks and channels are not changed. Calling it twice adds a second full set (new channels, new tracks).
A stem file that cannot be decoded is unspecified. No file writing, no tempo/time-signature change, no GUI.

## Acceptance criteria
- [ ] A 2-stem bundle (WAVs written by the test) adds 2 sample tracks named after the stems, in bundle order, and
      returns 2.
- [ ] Each track's mixer channel is a new channel named after the stem, with one send to master.
- [ ] Each track has one clip at position 0 holding the stem's file (compare with `PathUtil::toAbsolute(sampleFile())`:
      LMMS may store the path in a shortened `prefix:` form), with `length() == sampleLength()` and `length() > 0`.
- [ ] An empty bundle returns 0 and adds no track and no channel.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `StemImportTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI, no GUI, no `Song`/`Track`/`Mixer`/`SampleClip` changes,
  no `StemBundle` changes, no plugin.
- No residual track, no "original mix" track, no tempo detection (later packages).

## Git
- Branch `wp-1004-stem-tracks` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1004: addStemTracks - stems as sample tracks on own mixer channels`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1004-stem-tracks.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was done
Exactly the 5 files from the spec, no others touched:
- `include/StemImport.h` (new) - `LMMS_EXPORT int addStemTracks(const StemBundle& bundle, Song* song);`, include guard
  `LMMS_STEM_IMPORT_H`, forward declarations, GPL header like `StemBundle.h`.
- `src/core/StemImport.cpp` (new) - per stem, in vector order: `Engine::mixer()->createChannel()` FIRST (the verified
  pitfall: the track's mixer-channel model only gets its range at construction), set the channel's `m_name` to the stem
  name, `Track::create(Track::Type::Sample, song)` + `setName` + `mixerChannelModel()->setValue(channelIndex)`, then
  one `createClip(TimePos(0))` with `setSampleFile(stem.filePath)` (auto-resize kept). Returns `stems.size()`.
- `src/core/CMakeLists.txt` - one added line `core/StemImport.cpp` directly after `core/StemBundle.cpp`.
- `tests/src/core/StemImportTest.cpp` (new) - QtTest, `QTEST_GUILESS_MAIN`, `Engine::init(true)`/`destroy()`, WAV
  fixtures via a tiny 16-bit PCM writer in a `QTemporaryDir`.
- `tests/CMakeLists.txt` - one added line `src/core/StemImportTest.cpp` directly after `src/core/StemBundleTest.cpp`.

### Acceptance criteria - evidence

Build + full unit-test run (skill `lz-build`, build dir kept at `<workspace>/.builds/wp-1004` for reuse):

```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out <workspace>/.builds/wp-1004
exit=0
$ grep -c "warning:" <workspace>/.builds/wp-1004/lz_build.log
0
$ grep -E "tests passed|StemImportTest" <workspace>/.builds/wp-1004/lz_build.log
 9/10 Test  #8: StemImportTest ...................   Passed    0.51 sec
100% tests passed, 0 tests failed out of 10
```

All 10 ctest lines:

```
 1/10 Test  #2: AudioBufferTest ..................   Passed    0.02 sec
 2/10 Test  #4: MathTest .........................   Passed    0.02 sec
 3/10 Test  #1: ArrayVectorTest ..................   Passed    0.02 sec
 4/10 Test  #5: ProjectVersionTest ...............   Passed    0.02 sec
 5/10 Test  #7: StemBundleTest ...................   Passed    0.02 sec
 6/10 Test  #6: RelativePathsTest ................   Passed    0.02 sec
 7/10 Test #10: AutomationTrackTest ..............   Passed    0.47 sec
 8/10 Test  #3: AutomatableModelTest .............   Passed    0.50 sec
 9/10 Test  #8: StemImportTest ...................   Passed    0.51 sec
10/10 Test  #9: TimelineTest .....................   Passed    0.52 sec
```

The `StemImportTest` itself (covers criteria 1-4; two 16-bit PCM WAVs, 44100 and 22050 frames, written to a
`QTemporaryDir`):

```
$ QT_QPA_PLATFORM=offscreen $B/tests/StemImportTest
********* Start testing of StemImportTest *********
PASS   : StemImportTest::initTestCase()
PASS   : StemImportTest::twoStems()
PASS   : StemImportTest::emptyBundle()
PASS   : StemImportTest::cleanupTestCase()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 444ms
********* Finished testing of StemImportTest *********
```

- [x] 2-stem bundle adds 2 sample tracks named after the stems, in bundle order ("drums", "bass" - deliberately not
      alphabetical, to pin vector order), returns 2 (`twoStems`).
- [x] Each track's `mixerChannelModel()->value()` equals a NEW channel index `channelsBefore + i` (`createChannel()`
      returns the index before the append); channel `m_name` equals the stem name; exactly one send,
      `receiverIndex() == 0` (master), `amount()->value() == 1.0f`.
- [x] Each track has exactly 1 clip, `startPosition().getTicks() == 0`,
      `PathUtil::toAbsolute(clip->sampleFile()) == PathUtil::toAbsolute(stem.filePath)`,
      `length().getTicks() == sampleLength().getTicks()` and `> 0`.
- [x] Empty bundle returns 0; track count and `numChannels()` unchanged (`emptyBundle`).
- [x] Build warning-free (0 `warning:` lines in the lz_build log) and all 10 unit tests pass, incl. `StemImportTest`.

### Notes
- My first test run FAILed on its own off-by-one: I expected channel `channelsBefore + i + 1`, but
  `Mixer::createChannel()` returns `m_mixerChannels.size()` BEFORE the append, so the i-th new channel is at
  `channelsBefore + i` (channel 0 is master, already counted in `numChannels()`). The implementation was correct;
  the expectation in the test was fixed.
- No PROPOSE items; nothing outside the 5 files needed changing. No push, no merge.
