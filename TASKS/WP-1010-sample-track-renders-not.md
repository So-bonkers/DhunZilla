---
id: WP-1010
title: Sample-track renders are repeatable - a running export is not disturbed by playback notifications
phase: A
status: ready
depends_on: [WP-1004]
estimate_agent_hours: 1
human_review: none
touches: [src/core/SampleClip.cpp, src/tracks/SampleTrack.cpp, include/SamplePlayHandle.h, src/core/SamplePlayHandle.cpp, tests/src/core/SampleTrackExportTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Verified here on `main` at 4440d132dbbe: same project, same binary, headless `lmms render` - renders of a project with
a sample track are NOT repeatable. With the two fixture projects the hidden check uses (bpm 120; project `one`: one
sample track with one 44100-frame clip at position 0; project `three`: three sample tracks, one clip each at position
0), 8 renders in a row of the SAME project gave 3 different results for `one` and 3 for `three`: 5 of the 8 `one`
renders shared one md5 (-17.7 dB against the correct render), the others -16.8 dB and -15.9 dB; 6 of 8 `three` renders
shared one md5 (-18.4 dB), the others -22.1 dB and -17.8 dB. The render an undisturbed engine produces appeared once in
8 for `one` and not at all in that batch for `three`. Every bad render has exactly one gap of silence INSIDE the audio
- starting on a period boundary (frames 256, 512, 1024, 1280 and 2048 in the runs measured) and 99..407 frames long -
and the good render has none. The loop papers over this with `render_matches` (best of 4) and the brief calls it
"sample-track renders are not repeatable"; this package fixes it so that ONE render decides.

What actually happens (measured, and reproducible with the recipe below): during `lmms render` the project is loaded on
the GUI thread while the render thread already runs periods. A playback notification reaches
`SampleClip::playbackPositionChanged()` *after* the render has started - that slot is connected to
`Song::playbackStateChanged()`, to `Song::playbackPositionJumped()`, to the clip's own `dataChanged()` and to the
track's muted model `dataChanged()` (see the constructor of `SampleClip`), and it is called from
`SampleTrack::updateClips()` as well. That slot does two things:
`Engine::audioEngine()->removePlayHandlesOfTypes(getTrack(), PlayHandle::Type::SamplePlayHandle)` and
`SampleTrack::setPlayingClips(false)`. So mid-render
1. the play handle that is currently playing the clip is deleted - the render loses the rest of that period
   (`framesPerPeriod()` is 256), which is the silent gap, and
2. the clip is no longer marked playing, so it is re-triggered from `SampleTrack::play()`'s `sampleStart` - an integer
   frame count taken from `Engine::framesPerTick()`, which at 120 bpm and 44.1 kHz is 459.375 frames per tick - so from
   there the sample plays from a position that is a fraction of a sample off the position it would have had. That is
   the "-15..-23 dB / sub-sample start offset" difference; where it happens depends on thread scheduling, which is why
   it looks like a 1-in-4 flakiness rather than a bug. It is not a resampler problem: the sample-rate ratio is 1.0 for
   these fixtures and the sample data itself is played exactly.

Fixing all of it makes the renders byte-identical: with the reference, 8 renders of `one` and 8 of `three` all have one
and the same md5 each, they equal the undisturbed render exactly, and the longest silent run inside the audio is 1
frame (14 of 14 renders over two runs, also under build load). Leaving out only the
`SampleClip::playbackPositionChanged()` guard brings the bad renders and their silent gaps back, so that slot is the one
the render trips over; the other two changes are what the spec asks for on top of it.

Existing code this package reuses/keeps (read it first, do not reimplement): `SampleClip::playbackPositionChanged()`
and the signals it is connected to (`src/core/SampleClip.cpp`, its constructor), `SampleTrack::updateClips()` /
`setPlayingClips()` / `play()` (`src/tracks/SampleTrack.cpp` - `play()` is the code that re-triggers the clip and
computes `sampleStart`; it stays as it is), `SamplePlayHandle` (`include/SamplePlayHandle.h`,
`src/core/SamplePlayHandle.cpp`: `totalFrames()`, `isFinished()`, `framesDone()`), `Song::isExporting()`/
`startExport()`/`stopExport()` (`include/Song.h`). Precedent for the guard: an export already ignores things that
belong to interactive playback - `src/tracks/InstrumentTrack.cpp` ignores external MIDI when
`Engine::getSong()->isExporting()`, `src/core/Track.cpp:446` and `src/gui/widgets/Oscilloscope.cpp` do the same.
Test style: `tests/src/core/StemImportTest.cpp` / `tests/src/tracks/AutomationTrackTest.cpp`
(`Engine::init(true)` in `initTestCase`, `Engine::destroy()` in `cleanupTestCase`, fixtures in a `QTemporaryDir`);
`addStemTracks()` (`include/StemImport.h`) is the quickest way to get a song with a real sample track and clip.

Reproduce it before you change anything (this is the evidence the handoff report needs):
```
B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
# a project with one sample track, one 44100 Hz stereo 1 s WAV clip at pos 0, bpm 120 - see the pitfall below
for i in $(seq 1 8); do QT_QPA_PLATFORM=offscreen "$B/lmms" render proj.mmp -f wav -o r$i.wav >/dev/null; done
md5sum r*.wav            # on main: 3 different hashes for 8 renders of the same project
```
A `lmms render` can also abort AFTER writing the WAV (rc 134, "QThread: Destroyed while thread is still running") -
that is the separate, still open WP-1009; retry such a run and do not confuse it with this bug.

Pitfalls (verified, they cost me an hour):
- `DefaultTicksPerBar` is 192, so at 120 bpm one second is 96 ticks: a hand-written `<sampleclip ... len="96">` for a
  44100-frame 44100 Hz WAV. A hand-written `len` that is shorter than the sample truncates playback at the clip end and
  produces a different (and perfectly correct) render - do not chase that.
- `diff`ing two renders' bytes will not tell you which render is right; look for the silent gap (one period at least,
  up to a bit more because the re-trigger lands between ticks).
- Do not "fix" this by making the render quieter/louder, by changing `framesPerPeriod`, or by touching the resampler.

## Spec - normative (this task file is the contract)

### Files (these 6 source files, plus the task file; stage no others)
- `src/core/SampleClip.cpp` - `SampleClip::playbackPositionChanged()` only.
- `src/tracks/SampleTrack.cpp` - `SampleTrack::updateClips()` only.
- `include/SamplePlayHandle.h` - two new private data members of `class SamplePlayHandle` (no new public API).
- `src/core/SamplePlayHandle.cpp` - the `SamplePlayHandle(Sample* sample, bool ownAudioBusHandle)` constructor and
  `SamplePlayHandle::totalFrames()`.
- `tests/src/core/SampleTrackExportTest.cpp` (new) - QtTest class `SampleTrackExportTest`,
  `QTEST_GUILESS_MAIN(SampleTrackExportTest)`, GPL header like the other tests.
- `tests/CMakeLists.txt` - ONE added line `	src/core/SampleTrackExportTest.cpp` directly after
  `	src/core/RelativePathsTest.cpp`.
(+ `TASKS/WP-1010-sample-track-renders-not.md` with the Handoff report filled.)

### Behaviour

1. `SampleClip::playbackPositionChanged()`: while `Engine::getSong()->isExporting()` is true the function does
   NOTHING at all - it returns before it calls `Engine::audioEngine()->removePlayHandlesOfTypes(...)` and before it
   calls `SampleTrack::setPlayingClips(false)`. While `isExporting()` is false it behaves exactly as it does today:
   both of those happen.
2. `SampleTrack::updateClips()`: the same rule - while `Engine::getSong()->isExporting()` is true it does nothing at
   all, otherwise exactly what it does today (`removePlayHandlesOfTypes` then `setPlayingClips(false)`).
3. A `SamplePlayHandle` fixes the sample window it plays when it is constructed: it stores the sample's
   `startFrame()` and `endFrame()` in two new private members in that constructor, and `totalFrames()` is computed
   from those stored values (`(end - start) * (Engine::audioEngine()->outputSampleRate() / m_sample->sampleRate())`) -
   it must NOT read `m_sample->startFrame()` / `m_sample->endFrame()` any more. Effect, and what the test checks: for a
   sample whose window is `0..4410` at construction, `totalFrames()` stays 4410 after the clip is re-triggered and the
   sample's window has moved to `918..4410`, and the handle still plays
   `ceil(totalFrames() / Engine::audioEngine()->framesPerPeriod())` periods before `isFinished()` becomes true.
4. What must NOT change: `SampleTrack::play()` (including its `sampleStart` / `samplePlayLength` arithmetic and its
   re-triggering of a clip that is not playing), `SampleClip`'s other slots and signals, `SampleClip::setIsPlaying`,
   the audio engine and its play-handle bookkeeping, `Mixer`, `AudioBusHandle`, `Sample`/`AudioResampler`,
   `ProjectRenderer`, `main.cpp`, the GUI. No new public API, no new option, no new file format version, no new
   dependency.
5. Measurable result: with the fix, headless renders of the same project with the same binary are repeatable. For a
   project with sample tracks and clips at position 0 (one clip, and three clips on three tracks), 8 renders in a row
   of the same project must all be the same audio - each render within -60 dB of the render of that project by an
   undisturbed engine, at a lag of at most 4 frames; and no render may contain a run of 256 or more silent frames
   between its first and its last sound (a dropped period is at least `framesPerPeriod()` = 256 frames long). The
   three-clip project must still play all three stems: one of up to 4 renders within -20 dB (lag at most 4) of the
   plain sample-wise sum of the three stem WAVs.

## Acceptance criteria
- [ ] Before the fix, the reproduction above shows different md5 hashes for the 8 renders of the same project (paste
      them). After the fix, the same 8 renders have one and the same md5 (paste them), for BOTH a one-clip project and
      a three-clips-on-three-tracks project.
- [ ] In one of the BAD renders you found, show the dropout: 256 or more consecutive zero frames between the first and
      the last non-zero frame of the WAV (paste the count and where it is); in a fixed render there is none (paste the
      command you used).
- [ ] `SampleTrackExportTest` passes (paste the output): during `startExport()` neither `SampleClip::playbackPositionChanged()`
      nor `SampleTrack::updateClips()` clears the clip's `isPlaying()`, after `stopExport()` both still do, and a
      `SamplePlayHandle` created for a `0..4410` window still reports `totalFrames() == 4410` after the sample's window
      has been moved to `918..4410`.
- [ ] Nothing else regressed: `QT_QPA_PLATFORM=offscreen "$B/lmms" render data/projects/demos/Ashore.mmpz -f wav -o out.wav`
      still exits 0 and gives a normal 16-bit WAV of the usual length (paste it).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `SampleTrackExportTest`.

## Out of scope - do NOT touch
- Everything except the 6 files above. In particular not `src/core/Song.cpp` (do not change `startExport`, the
  transport or the timeline), not `src/core/AudioEngine.cpp` (not the play-handle lists, not `removePlayHandlesOfTypes`,
  not the worker threads - that is WP-1009), not `src/core/ProjectRenderer.cpp`, `src/core/main.cpp`, `AudioDevice` or
  `AudioFileWave`, not `Sample`/`SampleBuffer`/`AudioResampler`, not the GUI code.
- No change to sample timing math (`sampleStart`, `startTimeOffset`, `framesPerTick` rounding), to
  `framesPerPeriod`, to the interpolation mode or to the render output format.
- No new signal/slot, no mutex around the clip's playing flag, no `QThread::terminate`, no test-only hooks.

## Git
- Branch `wp-1010-export-ignores-playback-notifications` from the current HEAD (the integration base: do not switch to main first).
  Commit: `WP-1010: sample-track renders repeatable - exports ignore playback notifications`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1010-sample-track-renders-not.md` with the handoff
  filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

## What changed
Exactly the 6 files of the spec (+ this task file). `git diff --stat` against HEAD 4440d132d:
```
 include/SamplePlayHandle.h    |  5 +++++
 src/core/SampleClip.cpp       | 10 ++++++++++
 src/core/SamplePlayHandle.cpp |  9 ++++++++-
 src/tracks/SampleTrack.cpp    |  7 +++++++
 tests/CMakeLists.txt          |  1 +
 tests/src/core/SampleTrackExportTest.cpp | new, 253 lines
```
1. `src/core/SampleClip.cpp` - `playbackPositionChanged()` only: `if ( Engine::getSong()->isExporting() ) { return; }`
   before `removePlayHandlesOfTypes(...)` and before `setPlayingClips(false)`; nothing else in the file changed
   (constructor connections, `setIsPlaying`, `updateTrackClips`, ... untouched).
2. `src/tracks/SampleTrack.cpp` - `updateClips()` only: the same guard before `removePlayHandlesOfTypes(this, ...)`
   and `setPlayingClips(false)`. `play()` (its `sampleStart`/`samplePlayLength` arithmetic, its re-triggering),
   `setPlayingClips()`, the destructor - untouched.
3. `include/SamplePlayHandle.h` - two new private data members `f_cnt_t m_startFrame = 0; f_cnt_t m_endFrame = 0;`
   inside `class SamplePlayHandle`. No new public API, nothing moved, nothing renamed.
4. `src/core/SamplePlayHandle.cpp` - the `SamplePlayHandle(Sample*, bool)` constructor stores
   `m_sample->startFrame()`/`m_sample->endFrame()` into those members; `totalFrames()` is now
   `(m_endFrame - m_startFrame) * (outputSampleRate / m_sample->sampleRate())` and no longer reads the live
   `m_sample->startFrame()/endFrame()`. The other two constructors delegate to this one, so they get the same
   behaviour; for a sample whose window is never set (0..0, e.g. the metronome/`SamplePlayHandle(QString)`) the
   value is 0 before and after, as before.
5. `tests/src/core/SampleTrackExportTest.cpp` (new, QtTest, `QTEST_GUILESS_MAIN`, GPL header) and ONE line
   `	src/core/SampleTrackExportTest.cpp` directly after `	src/core/RelativePathsTest.cpp` in `tests/CMakeLists.txt`.

Deliberately NOT touched (out of scope): `Song.cpp`, `AudioEngine.cpp`, `ProjectRenderer.cpp`, `main.cpp`,
`AudioDevice`/`AudioFileWave`, `Sample`/`SampleBuffer`/`AudioResampler`, any GUI code, timing math,
`framesPerPeriod`, output format. No new signal/slot, no mutex, no test-only hook, no dependency.

## Test data (written by the agent, lives outside the repo, not committed)
`<workspace>/par/.test-WP-1010/` - `mkwavs.py` (three 16-bit stereo 44100 Hz WAVs of exactly 44100 frames,
bass 110 Hz / drums 440 Hz / vocal 880 Hz, ~0.15 full scale), `bundle/one.json` (1 stem) and
`bundle/three.json` (3 stems), `work/one.mmp` + `work/three.mmp` (built with `lmms importstems ... --bpm 120`),
`work/sum_one.wav`, `work/sum_three.wav` (plain sample-wise sums of the stems), `wavcheck.py` (WAV forensics:
`gap`/`show`/`cmp`/`sum`), `renders.sh`, `renderN.sh`, `allchecks.sh` (rerunnable: `allchecks.sh <build-dir>
<tag> <repo-dir>`), `log_before.txt` and `log_after.txt` (the transcripts pasted below).

Projects are the shape the context describes - bpm 120, clips at position 0, `len="96"` = 192 ticks/bar at
120 bpm for a 44100-frame sample, so no truncation:
```
$ grep -o '<head[^>]*bpm="[0-9]*"[^>]*>' work/one.mmp
<head timesig_numerator="4" masterpitch="0" timesig_denominator="4" mastervol="100" bpm="120"/>
$ grep -c '<track type="2"' work/one.mmp work/three.mmp       # type 2 = SampleTrack
work/one.mmp:1   work/three.mmp:3
$ grep -c '<sampleclip[^>]*pos="0"' work/one.mmp work/three.mmp
work/one.mmp:1   work/three.mmp:3
<sampleclip muted="0" autoresize="1" pos="0" src=<...>/bundle/bass.wav sample_rate="44100" off="0" len="96"/>
   (drums and vocal identical but for the file)
```

## Build and unit tests (skill lz-build; nothing built by hand)
```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)   # first, on the untouched tree
$ B=<workspace>/par/WP-1010-sample-track-renders-not/build/lzb.5KIav1
... 100% tests passed, 0 tests failed out of 12
$ # after the change, same dir reused:
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/lzb.5KIav1" | tail -1)
$ grep -c "warning:" $B/lz_build.log
0
$ grep -ic "warning:" $B/lz_build.log
0
$ (cd $B/tests && ctest)
...
100% tests passed, 0 tests failed out of 13
Total Test time (real) =   3.61 sec
```
The 13: AiDataTest, ArrayVectorTest, AudioBufferTest, AutomatableModelTest, AutomationTrackTest, MathTest,
ProjectVersionTest, RelativePathsTest, **SampleTrackExportTest**, SongLoadTest, StemBundleTest, StemImportTest,
TimelineTest.

Paths below are abbreviated: `<T>` = `<workspace>/par/.test-WP-1010`, `<B>` = `<repo>/build/lzb.5KIav1`
(with the fix), `<BB>` = `<repo>/build/lzb.before` (a complete build of the untouched tree at 4440d132d, made by
stashing the change - used for the "before" numbers).

## Acceptance criteria

- [x] **criterion 1 - repeatability.** 8 renders of the SAME project with the SAME binary
      (`bash <T>/allchecks.sh <build-dir> <tag> <repo-dir>`; each render is
      `QT_QPA_PLATFORM=offscreen lmms render <proj> -f wav -o r<i>.wav`).

BEFORE the fix (`<BB>`, tree at 4440d132d) - 3 different hashes for `one`, 2 for `three`:
```
--- one: md5sum of 8 renders of the same project
9da8b1aacb3622fb545b290c24a776e1  <T>/before2/one/r1.wav
9da8b1aacb3622fb545b290c24a776e1  <T>/before2/one/r2.wav
9da8b1aacb3622fb545b290c24a776e1  <T>/before2/one/r3.wav
9da8b1aacb3622fb545b290c24a776e1  <T>/before2/one/r4.wav
9da8b1aacb3622fb545b290c24a776e1  <T>/before2/one/r5.wav
20ed7432a7578823d2de93765d756805  <T>/before2/one/r6.wav
fde28d58137d04ca0f03847d50e61d51  <T>/before2/one/r7.wav
9da8b1aacb3622fb545b290c24a776e1  <T>/before2/one/r8.wav
--- three: md5sum of 8 renders of the same project
d8541c5ab73e1dc460d4d46dffea02bc  <T>/before2/three/r1.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r2.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r3.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r4.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r5.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r6.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r7.wav
6526c2914d46a3c5e8ac8a04f0d91e1a  <T>/before2/three/r8.wav
```
Two earlier batches of 8 and 12 unfixed renders of the same fixtures (`<T>/base`, `<T>/base_more_*`, from the
first build of the untouched tree) gave the same picture - 3 and 5 different hashes, a long silent run in every
render. A third unfixed build dir (`<repo>/build/lzb.negative`, 8 more renders of `one`, `<T>/neg_one`) produced
3 hashes, 2 of them the *correct* `35a29e2c4ba35d26b05d60fb377ac595` with no gap - the 1-in-N flakiness the
context describes.

AFTER the fix (`<B>`) - one hash for `one`, one for `three`:
```
--- one: md5sum of 8 renders of the same project
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r1.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r2.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r3.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r4.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r5.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r6.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r7.wav
35a29e2c4ba35d26b05d60fb377ac595  <T>/after/one/r8.wav
--- three: md5sum of 8 renders of the same project
941879a2c7a5c8ba130dbb10b6993179  <T>/after/three/r1.wav   (r2..r8 identical to r1)
```

- [x] **criterion 2 - the dropout, and its absence.** `python3 -I <T>/wavcheck.py gap <wavs>` prints, per file,
      the first and the last non-zero frame and the longest run of frames whose L+R are both exactly 0 between them.
      Every bad render has such a run, starting on a period boundary (256/512/1024/1280/2048/2304/2816) and
      99..453 frames long; `python3 -I <T>/wavcheck.py show <wav>` prints the samples around it:
```
$ python3 -I <T>/wavcheck.py gap <T>/before2/one/r*.wav          # BEFORE the fix
<T>/before2/one/r1.wav: 88064 frames @44100 Hz md5=9da8b1aacb3622fb545b290c24a776e1 first=4 last=44099 longest_silent_run=407 at_frame=512
<T>/before2/one/r6.wav: ... md5=20ed7432a7578823d2de93765d756805 first=4 last=44099 longest_silent_run=99  at_frame=1280
<T>/before2/one/r7.wav: ... md5=fde28d58137d04ca0f03847d50e61d51 first=4 last=44099 longest_silent_run=453 at_frame=2304
(all 8 `one` and all 8 `three` before-render have such a run: 407, 407, 407, 407, 407, 99, 453, 407 and
 400, 407, 407, 407, 407, 407, 407, 407)

$ python3 -I <T>/wavcheck.py show <T>/before2/one/r1.wav
<T>/before2/one/r1.wav: 88064 frames, first non-zero frame 4, last non-zero frame 44099
  longest silent run: 407 frames, frames 512..918
  frame 511 = [4867, 4867]  (last one before the gap)
  frames 512..514 = [0, 0] [0, 0] [0, 0]
  frame 919 = [4761, 4761]  (first one after the gap)
```
      407 >= `framesPerPeriod()` = 256, and the re-trigger lands at frame 919 = 512 + 407 (918 = 2 * 459.375, the
      rounded tick multiple). In a fixed render the same command finds nothing:
```
$ python3 -I <T>/wavcheck.py gap <T>/after/one/r*.wav <T>/after/three/r*.wav
<T>/after/one/r1.wav:   88064 frames @44100 Hz md5=35a29e2c4ba35d26b05d60fb377ac595 first=4    last=44098 longest_silent_run=1 at_frame=2206
   (all 16 fixed renders: longest_silent_run=1)
$ python3 -I <T>/wavcheck.py show <T>/after/one/r1.wav
  longest silent run: 1 frames, frames 2206..2206
  frame 2205 = [76, 76]  (last one before the gap)
  frames 2206..2208 = [0, 0] [-76, -76] [-153, -153]
```
      - a single zero frame where the 110 Hz sine crosses zero, not a dropped period.

- [x] **criterion 3 - `SampleTrackExportTest` passes.**
```
$ QT_QPA_PLATFORM=offscreen <B>/tests/SampleTrackExportTest
********* Start testing of SampleTrackExportTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : SampleTrackExportTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : SampleTrackExportTest::initTestCase()
PASS   : SampleTrackExportTest::exportIgnoresPlaybackNotifications()
PASS   : SampleTrackExportTest::sampleWindowFixedAtConstruction()
PASS   : SampleTrackExportTest::cleanupTestCase()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 547ms
********* Finished testing of SampleTrackExportTest *********
```
      `exportIgnoresPlaybackNotifications()` builds a real sample track with `addStemTracks()`, and checks the clip's
      `isPlaying()` after (a) `QMetaObject::invokeMethod(clip, "playbackPositionChanged")`, (b)
      `SampleTrack::updateClips()` and (c) the song's own `playbackStateChanged()` signal - before the export all
      three clear the flag, between `startExport()` and `stopExport()` none of them does, after `stopExport()` all
      three clear it again. `sampleWindowFixedAtConstruction()` gives a `Sample` the window `0..4410`, constructs a
      `SamplePlayHandle`, moves the window to `918..4410` and checks `totalFrames() == 4410` still holds and that the
      handle plays `ceil(4410/framesPerPeriod())` = 18 periods before `isFinished()` turns true.
      Proof the test is not vacuous - built against the untouched sources (change stashed, `--target
      SampleTrackExportTest`) the two new tests fail with exactly those two behaviours:
```
FAIL!  : SampleTrackExportTest::exportIgnoresPlaybackNotifications() 'clip->isPlaying()' returned FALSE. (playbackPositionChanged() cleared the clip during an export)
   Loc: [../../../tests/src/core/SampleTrackExportTest.cpp(178)]
FAIL!  : SampleTrackExportTest::sampleWindowFixedAtConstruction() Compared values are not the same
   Actual   (handle.totalFrames()): 3492
   Expected (window)              : 4410
   Loc: [../../../tests/src/core/SampleTrackExportTest.cpp(231)]
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted, 514ms
```

- [x] **criterion 4 - nothing else regressed.** Same command before and after, same numbers
      (`signal_rms` in int16 units matches the 5498.3895 that WP-1001 measured for this project):
```
$ QT_QPA_PLATFORM=offscreen <B>/lmms render data/projects/demos/Ashore.mmpz -f wav -o <T>/after/ashore.wav; echo rc=$?
rc=0
<T>/after/ashore.wav: 2ch 16bit 44100Hz frames=5594368 (126.856 s) peak=32767 signal_rms=5498.54
$ # same project with the untouched build <BB>:
rc=0
<T>/before2/ashore.wav: 2ch 16bit 44100Hz frames=5594368 (126.856 s) peak=32767 signal_rms=5498.54
```
      Ashore has 43 `<track` elements and no sample track and no `<sampleclip`
      (`grep -o '<track type="[0-9]*"' | sort | uniq -c` on `lmms dump` -> 21 x type 1, 19 x type 0, 2 x type 5,
      1 x type 6), so the touched code is not on its render path; the identical `signal_rms` and length confirm it.

- [x] **criterion 5 - build warning-free, all unit tests pass.** See "Build and unit tests" above:
      `grep -c "warning:" <B>/lz_build.log` = 0 (and 0 case-insensitively), ctest `100% tests passed, 0 tests
      failed out of 13`, SampleTrackExportTest included.

## Measurable result (spec section 5)
* `one`: all 8 renders md5 `35a29e2c4ba35d26b05d60fb377ac595`; `three`: all 8 md5 `941879a2c7a5c8ba130dbb10b6993179`;
  no render contains a run of 256 or more silent frames between its first and last sound (longest run = 1 frame).
* Reference = what the sample itself says the audio must be, i.e. the plain sample-wise sum of the stem WAVs
  (`<T>/work/sum_one.wav`, `<T>/work/sum_three.wav`):
```
$ python3 -I <T>/wavcheck.py cmp <T>/work/sum_one.wav   <T>/after/one/r1.wav
<T>/after/one/r1.wav   vs <T>/work/sum_one.wav:   best -70.8 dB at lag 1 frames
$ python3 -I <T>/wavcheck.py cmp <T>/work/sum_three.wav <T>/after/three/r1.wav
<T>/after/three/r1.wav vs <T>/work/sum_three.wav: best -75.5 dB at lag 1 frames
```
  (the same comparison for a BEFORE render: -20.2 dB). So all three stems are still audible, at a lag of 1 frame
  (< 4) and far inside -20 dB. The -70..-75 dB residual is the float-render/16-bit-rounding noise floor
  (~1-2 LSB of a ~4900-LSB signal) plus that 1-frame render lag - i.e. the render plays the sample data exactly.
* An undisturbed render also came out of the UNFIXED binary by luck (2 of 20 renders, md5 `35a29e2c...`, no gap);
  the fixed renders are bit-identical to it:
```
$ python3 -I <T>/wavcheck.py cmp <T>/neg_one/r2.wav <T>/after/one/r1.wav     # identical bytes -> -inf dB
<T>/after/one/r1.wav vs <T>/neg_one/r2.wav: best -999.0 dB at lag 0 frames
$ python3 -I <T>/wavcheck.py cmp <T>/neg_one/r2.wav <T>/before2/one/r1.wav   # a bad render, for contrast
<T>/before2/one/r1.wav vs <T>/neg_one/r2.wav: best -20.2 dB at lag 1 frames
```

## Notes, not changes
* A render of these fixtures sometimes exits rc 134 (`QThread: Destroyed while thread is still running`) or rc 1
  AFTER writing the WAV. That is the still open WP-1009, unchanged by this package; `allchecks.sh` retries such a
  run and the retry's output is what is hashed. Observed once in ~28 unfixed renders (`<T>/base_more_one/r2`) and
  not once in the 16 fixed renders reported above - not claimed as an effect of this change.
* While measuring I found that a build dir configured with `--target <something>` renders `Ashore.mmpz` as pure
  silence - such a dir has no plugin `.so` files (`find <B>/plugins -name '*.so' | wc -l` -> 0 vs 76 in a full
  build), so its instrument plugins are simply missing. That is a build-target artefact, not a behaviour change;
  all before/after numbers above come from two complete builds (`<repo>/build/lzb.before` = untouched tree,
  `<repo>/build/lzb.5KIav1` = this change; the partial `build/lzb.negative` was deleted afterwards, its renders
  are kept under `<T>/neg_one`).
* No `PROPOSE:` - nothing outside the 6 files needed to change.

