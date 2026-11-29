---
id: WP-1013
title: projectSummary() - read the session (tempo, tracks with clips, mixer) of a song as one JSON object
phase: C
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/ProjectSummary.h, src/core/ProjectSummary.cpp, src/core/CMakeLists.txt, tests/src/core/ProjectSummaryTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
The copilot (adoption plan §4b, "Read the session") has to answer questions about the open project - "which track
clips?", "what is routed where?", "how long is this?" - so it first needs the session as data. Later packages put
this JSON in front of a local model and combine it with per-track audio analysis (`lmms rendertracks`). This package
is only the read: one core function that turns the current state of a `Song` into a `QJsonObject`. No CLI, no GUI, no
network, no model call.
Existing code this package reuses (read it first, do not reimplement it): `Song` (`include/Song.h`: `getTempo()`,
`getTimeSigModel()` -> `numeratorModel()`/`denominatorModel()`, `length()`, `tracks()`, `isModified()`),
`Track` (`include/Track.h`: `name()`, `type()`, `isMuted()`, `isSolo()`, `getClips()`), `Clip`
(`include/Clip.h`: `startPosition()`, `length()`; ticks through `TimePos::getTicks()`), `SampleClip::sampleFile()`
(`include/SampleClip.h`), `SampleTrack::mixerChannelModel()` / `InstrumentTrack::mixerChannelModel()`, `Mixer` and
`MixerChannel`/`MixerRoute` (`include/Mixer.h`: `numChannels()`, `mixerChannel(i)`, `m_name`, `m_volumeModel`,
`m_muteModel`, `m_soloModel`, `m_sends`, `MixerRoute::receiverIndex()`/`amount()`); the test set-up of
`tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in `initTestCase`, `Engine::destroy()` in
`cleanupTestCase`) and the project-writing test helper of `tests/src/core/AiDataTest.cpp`. Qt's `QJsonObject` /
`QJsonArray` are already used in LMMS core - no new dependency.

Verified facts you need (measured on this base; do not re-derive them):
- A song built through the song model has its tracks in `Song::tracks()` order, and `Track::getClips()` returns its
  clips in the order they were added - which for a loaded project is NOT sorted by position.
- `Song::length()` is the song's own cached length in WHOLE bars (`Song::updateLength()`: the largest clip end
  position over all tracks, divided by the project's ticks-per-bar). With a 5/4 project, ticks-per-bar is 240.
- Only sample tracks and instrument tracks own a mixer-channel model. A **pattern** track does not, even though it
  plays instruments - `PatternTrack` derives from `Track`, not from `InstrumentTrack`. Casting a pattern track to
  `InstrumentTrack` is undefined behaviour and crashes about one run in three.
- Three values of `Track::Type` can never reach a summary, because they can never be in `Song::tracks()`:
  `Track::create()` returns `nullptr` for `Event` and `Video` (their cases are commented out in
  `src/core/Track.cpp`), and `TrackContainer::addTrack()` (`src/core/TrackContainer.cpp`) does not add a
  `HiddenAutomation` track to its track list - a song's hidden automation track is not a track in the list. Keep
  your switch exhaustive if you like, but nothing those three produce can ever be read back: the four words in the
  table below are all a summary can produce.
- A **loaded** pattern track lists one extra empty clip (position 0, length 0) next to the clips the file has.
  Report what `getClips()` gives; do not filter it out.
- Nothing in the engine reacts to `MixerChannel::m_soloModel` (the mute-everything-else handling of a solo is
  connected in the GUI's `MixerView`), so headless it simply reads back the value you set - a test can solo a
  channel after loading without moving any other channel's mute state.
- A project file stores sample paths in a shortened form: `<sampleclip src="drums/kick01.ogg">` loads as
  `sampleFile() == "factorysample:drums/kick01.ogg"`, and a sample that cannot be found loads with an empty
  `sampleFile()`. Both must reach the summary unchanged.
- A fresh engine has exactly one mixer channel: index 0, named `Master`, volume 1, no sends.
- A project file that skips mixer channel numbers (`num="0"`, `num="1"`, `num="3"`) makes LMMS allocate the holes
  while loading, named `Channel 2`, `Channel 4`, ... with volume 1 and no sends, so `numChannels()` is the highest
  number used plus one. Report those channels like any other - `name` is simply `channel->m_name`.
- `QJsonObject` orders its keys itself (alphabetically when serialized); the key order inside one object is not
  something you can or should control.
- `std::sort` from libstdc++ happens to keep ties for short ranges (it uses insertion sort below ~40 elements), so
  an unstable sort looks correct in a small test and is wrong in a big one. Use `std::stable_sort`.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/ProjectSummary.h` (new) - the function below, in `namespace lmms`, include guard `LMMS_PROJECT_SUMMARY_H`,
  GPL header like `include/StemImport.h`. Forward-declare `class Song;`; include `"lmms_export.h"` and
  `<QJsonObject>`.
- `src/core/ProjectSummary.cpp` (new) - the implementation.
- `src/core/CMakeLists.txt` - ONE added line `	core/ProjectSummary.cpp` in the existing alphabetical run of
  `core/Project*` entries: after `	core/ProjectRenderer.cpp`, before `	core/ProjectVersion.cpp`.
- `tests/src/core/ProjectSummaryTest.cpp` (new) - QtTest class `ProjectSummaryTest`,
  `QTEST_GUILESS_MAIN(ProjectSummaryTest)`; project files written into a `QTemporaryDir` (never fixed paths).
- `tests/CMakeLists.txt` - ONE added line `	src/core/ProjectSummaryTest.cpp` in the existing sorted run: after
  `	src/core/MathTest.cpp`, before `	src/core/ProjectVersionTest.cpp`.
(+ `TASKS/WP-1013-project-summary.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {
class Song;
LMMS_EXPORT QJsonObject projectSummary(Song* song);
}
```
Needs an initialized engine (the mixer part reads `Engine::mixer()`). `nullptr` gives an empty object
(`projectSummary(nullptr)` equals `QJsonObject()`).

### Shape of the object (exact key names, exact order of the arrays)
Top level, these keys and no others:
- `tempo` - integer, `song->getTempo()`.
- `timeSignature` - an object with these keys and no others: integer `numerator` and integer `denominator`, from
  `song->getTimeSigModel().numeratorModel()` / `.denominatorModel()`.
- `length` - integer, `song->length()`: the song's own length in whole bars as described above. Do not compute a
  length yourself.
- `tracks` - array, one object per entry of `song->tracks()`, in that order, including track types the summary does
  not know specially. The key is always there: a song without tracks gives `"tracks": []`.
- `mixerChannels` - array, one object per mixer channel for the indices `0` to `Engine::mixer()->numChannels() - 1`
  in that order (index 0 is master). Nothing is filtered out, nothing is added.

Each entry of `tracks`, these keys and no others:
- `name` - string, `track->name()`.
- `type` - string, the track type as one stable word: `instrument`, `pattern`, `sample`, `automation` for
  `Track::Type::Instrument`, `Pattern`, `Sample`, `Automation`; `unknown` for any other value (see the verified
  fact above: no other value can appear today).
- `muted` - bool, `track->isMuted()`. `solo` - bool, `track->isSolo()`.
- `mixerChannel` - integer: the value of the track's `mixerChannelModel()` for a sample track or an instrument
  track; `-1` for every other track type (a pattern track and an automation track both have none).
- `clipCount` - integer, the number of clips on the track.
- `clips` - array of one object per clip, with `clips.size() == clipCount`, **sorted by `position` ascending**;
  clips with the same `position` keep the order `Track::getClips()` gives them (a stable sort - do not sort by
  length, and do not use an unstable sort). The tie order has to hold for a track with many clips, not just for
  two. The key is always there: a track without clips gives `"clips": []`.

Each entry of `clips`, these keys and no others:
- `position` - integer, the clip's start in ticks (`startPosition().getTicks()`).
- `length` - integer, the clip's length in ticks (`length().getTicks()`).
- `sampleFile` - string; present exactly for sample clips (a clip that is a `SampleClip`), with exactly the value of
  `SampleClip::sampleFile()`, empty string included. Not present for any other clip type - every pattern clip gets
  no `sampleFile` key, whether it sits on an instrument track or on a pattern track.
  Never resolve a path: do not call `PathUtil::toAbsolute` (or anything else that expands it). What the song stores
  is what the summary says - `factorysample:drums/kick01.ogg`, another `prefix:` form or a path the project itself
  carries - so the summary never contains a machine-specific absolute path the project does not already contain.

Each entry of `mixerChannels`, these keys and no others:
- `index` - integer, `channel->index()`.
- `name` - string, `channel->m_name`.
- `volume` - number, `channel->m_volumeModel.value()` rounded to 2 decimals (`qRound(v * 100.0) / 100.0`), so one
  song always summarizes to identical JSON.
- `muted` - bool, `channel->m_muteModel.value()`. `solo` - bool, `channel->m_soloModel.value()`.
- `sends` - array, one object per entry of `channel->m_sends`, **sorted by `to` ascending**, each with these keys
  and no others: `to` - integer, `MixerRoute::receiverIndex()`; `amount` - number, `route->amount()->value()`
  rounded to 2 decimals the same way. The key is always there: a channel with no sends gives `"sends": []`.

The summary contains no data about FX chains, instruments, notes, automation nodes or controller connections - only
what is listed above.

### Read-only - normative
`projectSummary` must not change anything: not the song's `isModified()` flag (a song that was marked modified is
still marked modified afterwards), not its track list, not a clip's position, length or sample file, not the mixer
channel a track plays through, not any model value, and not a mixer route - neither its target channel nor its
amount - and it must not add or remove clips or mixer channels. Two calls on an unchanged song give equal
`QJsonObject`s (and identical `QJsonDocument(...).toJson()` bytes). Do not call
`Song::updateLength()`, `updateTracks()`, `Track::getClip(n)` (it creates a clip when out of range) or anything else
with side effects.

## Acceptance criteria
- [ ] `ProjectSummaryTest` (your own test) loads a project with at least one instrument, one pattern and one sample
      track plus a mixer with named channels, sends and a muted channel, and asserts the summary above: the top-level
      `tempo`/`timeSignature`/`length`, the track order, `type` words, track `muted`/`solo`, `mixerChannel` (`-1` for
      the pattern track), clip `position`/`length` sorted by position with ties in the order the track lists them
      (use enough clips at one position that a sort which is not stable would show up), `clipCount`,
      `sampleFile` only on sample clips, the channel list in index order with `volume`, `muted`, `solo` (solo at
      least one channel - set it with `Engine::mixer()->mixerChannel(i)->m_soloModel.setValue(true)` after loading)
      and `sends` sorted by `to`. Also assert the key set of at least the top-level object and one track, and that an
      empty project still gives `tracks`/`clips`/`sends` as arrays. Paste the commands and their output.
- [ ] `sampleFile` comes through exactly as the project stores it: a `<sampleclip src="drums/kick01.ogg">` appears as
      `factorysample:drums/kick01.ogg`, and the serialized JSON of that summary contains no `/home/` path.
- [ ] `projectSummary(nullptr)` is empty; a project with an empty `<trackcontainer type="song"/>` gives `"tracks": []`
      and exactly one mixer channel (master, volume 1, `sends` empty), `length` 0.
- [ ] Calling the summary twice in a row gives an identical object, and leaves `isModified()` (mark the song
      modified first, so clearing it would show) and every track, clip, track mixer channel and mixer-channel value -
      volume, mute, solo, and each send's target and amount - exactly as they were (assert the values, do not
      eyeball).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `ProjectSummaryTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI action, no GUI, no `Song`/`Track`/`Mixer`/`SampleClip`
  change, no change to `StemBundle`/`StemImport`/`aiData`, no plugin, no new dependency, no network.
- No FX chains, no instruments/notes, no automation values, no per-track audio analysis, no rendering, no schema
  versioning of the JSON, no writing the JSON to a file.

## Git
- Branch `wp-1013-project-summary` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1013: projectSummary - the session as one JSON object`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1013-project-summary.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was written - exactly the 5 files the spec names

| file | change |
|---|---|
| `include/ProjectSummary.h` | new; `LMMS_EXPORT QJsonObject projectSummary(Song* song);` in `namespace lmms`, forward-declared `class Song;`, guard `LMMS_PROJECT_SUMMARY_H`, GPL header like `StemImport.h`, includes `"lmms_export.h"` and `<QJsonObject>` |
| `src/core/ProjectSummary.cpp` | new; the implementation |
| `src/core/CMakeLists.txt` | one added line, in the `core/Project*` run after `core/ProjectRenderer.cpp`, before `core/ProjectVersion.cpp` |
| `tests/src/core/ProjectSummaryTest.cpp` | new; QtTest class `ProjectSummaryTest`, `QTEST_GUILESS_MAIN`, projects written into a `QTemporaryDir` |
| `tests/CMakeLists.txt` | one added line after `src/core/MathTest.cpp`, before `src/core/ProjectVersionTest.cpp` |

```
$ git diff -- src/core/CMakeLists.txt tests/CMakeLists.txt
diff --git a/src/core/CMakeLists.txt b/src/core/CMakeLists.txt
index 44594bcb6..bcaf3a4ee 100644
--- a/src/core/CMakeLists.txt
+++ b/src/core/CMakeLists.txt
@@ -64,6 +64,7 @@ set(LMMS_SRCS
 	core/PresetPreviewPlayHandle.cpp
 	core/ProjectJournal.cpp
 	core/ProjectRenderer.cpp
+	core/ProjectSummary.cpp
 	core/ProjectVersion.cpp
 	core/RemotePlugin.cpp
 	core/RenderManager.cpp
diff --git a/tests/CMakeLists.txt b/tests/CMakeLists.txt
index 7119d20b9..cec9b78cb 100644
--- a/tests/CMakeLists.txt
+++ b/tests/CMakeLists.txt
@@ -11,6 +11,7 @@ set(LMMS_TESTS
 	src/core/AudioEngineTeardownTest.cpp
 	src/core/AutomatableModelTest.cpp
 	src/core/MathTest.cpp
+	src/core/ProjectSummaryTest.cpp
 	src/core/ProjectVersionTest.cpp
 	src/core/RelativePathsTest.cpp
 	src/core/SampleTrackExportTest.cpp
```

Nothing else was touched: `git status` after the work shows only these five files plus this
task file.

Implementation notes:
- The interface is exactly the one in the spec; `projectSummary(nullptr)` returns `QJsonObject()`.
- Read-only by construction: the clips of a track and the sends of a channel are copied out of
  the model before sorting (`auto clips = track->getClips();`, `MixerRouteVector sends =
  channel->m_sends;`) and both are ordered with `std::stable_sort` - clips by
  `startPosition().getTicks()`, sends by `MixerRoute::receiverIndex()`; nothing else is sorted.
  No `updateLength()`, no `updateTracks()`, no `Track::getClip(n)`, no `Song::setModified`,
  no model `setValue` anywhere.
- A track's mixer channel is asked with `dynamic_cast<SampleTrack*>` / `dynamic_cast<InstrumentTrack*>`
  and is `-1` for anything else - a pattern track is never cast to `InstrumentTrack`.
- `sampleFile` is `SampleClip::sampleFile()` verbatim; nothing that expands a path
  (`PathUtil::toAbsolute` or anything else) is called.
- Volumes and send amounts are `qRound(v * 100.0) / 100.0`, so one song always gives identical
  JSON.
- `Track::Type` words: `instrument`, `pattern`, `sample`, `automation`, `unknown` in the default
  branch.

### Build - warning-free

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/lz_final" | tail -1)
$ echo "$B"
<workspace>/par/WP-1013-projectsummary-loaded-song-as/build/lz_final
$ grep -c "warning:" $B/lz_build.log
0
$ grep -c "error:" $B/lz_build.log
0
$ grep -n "ProjectSummary" $B/lz_build.log
539:[ 27%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ProjectSummary.cpp.o
746:[ 45%] Built target ProjectSummaryTest_autogen_timestamp_deps
762:[ 45%] Automatic MOC for target ProjectSummaryTest
777:[ 46%] Built target ProjectSummaryTest_autogen
805:[ 47%] Building CXX object tests/CMakeFiles/ProjectSummaryTest.dir/ProjectSummaryTest_autogen/mocs_compilation.cpp.o
806:[ 47%] Building CXX object tests/CMakeFiles/ProjectSummaryTest.dir/src/core/ProjectSummaryTest.cpp.o
835:[ 49%] Linking CXX executable ProjectSummaryTest
837:[ 49%] Built target ProjectSummaryTest
1451:[100%] Built target vectorscope
1452:[100%] Built target sf2player
1453:[100%] Built target xpressive
```

One fresh configure + full build of the final tree (`--test` also runs ctest, so the block below is
from the same log and the same binaries). Zero `warning:` and zero `error:` lines in the whole log, and
both new files compiled and linked: line 539 is the new source in `lmmsobjs`, lines 806/835/837 the new
test.

### Unit tests - all pass, including ProjectSummaryTest

```
   (ctest, run by lz_build.sh --test in the same build)
Test project <workspace>/par/WP-1013-projectsummary-loaded-song-as/build/lz_final/tests
 1/16 Test  #7: MathTest .........................   Passed    0.02 sec
 2/16 Test  #3: ArrayVectorTest ..................   Passed    0.03 sec
 3/16 Test  #4: AudioBufferTest ..................   Passed    0.03 sec
 4/16 Test #10: RelativePathsTest ................   Passed    0.02 sec
 5/16 Test  #9: ProjectVersionTest ...............   Passed    0.02 sec
 6/16 Test #13: StemBundleTest ...................   Passed    0.03 sec
 7/16 Test  #8: ProjectSummaryTest ...............   Passed    0.57 sec
 8/16 Test  #1: AiDataTest .......................   Passed    0.59 sec
 9/16 Test  #6: AutomatableModelTest .............   Passed    0.59 sec
10/16 Test #11: SampleTrackExportTest ............   Passed    0.57 sec
11/16 Test #12: SongLoadTest .....................   Passed    0.58 sec
12/16 Test  #5: AudioEngineTeardownTest ..........   Passed    0.64 sec
13/16 Test #14: StemImportTest ...................   Passed    0.58 sec
14/16 Test #16: AutomationTrackTest ..............   Passed    0.52 sec
15/16 Test #15: TimelineTest .....................   Passed    0.55 sec
16/16 Test  #2: AiSidecarClientTest ..............   Passed   15.95 sec

100% tests passed, 0 tests failed out of 16

Total Test time (real) =  15.95 sec
```

`ProjectSummaryTest` on its own:

```
$ export QT_QPA_PLATFORM=offscreen
$ $B/tests/ProjectSummaryTest
********* Start testing of ProjectSummaryTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : ProjectSummaryTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : ProjectSummaryTest::initTestCase()
PASS   : ProjectSummaryTest::testNullSongGivesEmptyObject()
PASS   : ProjectSummaryTest::testEmptyProjectStillGivesArrays()
The following errors occurred while loading:

Sample not found: drums/definitely_not_there.ogg

PASS   : ProjectSummaryTest::testSummaryOfLoadedProject()
The following errors occurred while loading:

Sample not found: drums/definitely_not_there.ogg

PASS   : ProjectSummaryTest::testSampleFileStaysExactlyAsStored()
The following errors occurred while loading:

Sample not found: drums/definitely_not_there.ogg

PASS   : ProjectSummaryTest::testRepeatableAndReadOnly()
PASS   : ProjectSummaryTest::cleanupTestCase()
Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 470ms
********* Finished testing of ProjectSummaryTest *********
```

The `Sample not found:` lines are LMMS's own `Song::collectError` output for the clip in the test project
whose sample deliberately does not exist (the case that proves `sampleFile` is stored verbatim and is
never resolved); they are printed by the loader, not by the summary, and all seven test functions pass.

### Acceptance criteria, one by one

- [x] **`ProjectSummaryTest` loads a project with instrument + pattern + sample track and a mixer
      with named channels, sends and a muted channel, and asserts the summary.**
      `testSummaryOfLoadedProject()` in `tests/src/core/ProjectSummaryTest.cpp` loads
      `sessionProjectXml()` - 5/4 at 132 bpm, four tracks (`Synth lead` instrument, `Pattern loop`
      pattern, `Drum breaks` sample, `Tempo ramp` automation) and five mixer channels written as
      `num="0"` Master, `num="1"` Drums (volume 0.5, sends to 4 and to 0 in that order), `num="2"`
      Lead (muted, volume 0.333), `num="4"` Reverb - `num="3"` is skipped so the hole loading
      allocates is part of the run.
      Asserted: `tempo` 132; `timeSignature` 5/4; `length` 4 (the rightmost clip is the pattern
      track's 720 + 240 = 960 ticks, 240 ticks per bar at 5/4); the track order by name; `type`
      words `instrument`/`pattern`/`sample`/`automation`; track `muted` (pattern track) and `solo`
      (sample track); `mixerChannel` 2, **-1 for the pattern track**, 1, -1 for the automation
      track; clips sorted by position (the instrument track's file order 480, 0, 240 comes back as
      0, 240, 480); **50 clips at position 240 keep the file's order** - the file lists lengths
      149 down to 100 there and the summary must list exactly 149, 148 … 100, one `QCOMPARE` per
      entry, and the 53-element range is far past the insertion-sort threshold an unstable
      `std::sort` would reorder - that this bites was checked by rebuilding the implementation
      with plain `std::sort` for the clips, which fails the run at the first tied clip
      (`Actual (actualPatternClips.at(i)): "240:124"`,
      `Expected (expectedPatternClips.at(i)): "240:149"`) and passes again with `stable_sort`
      back; `clipCount` 3/53/2/0 with `clips.size() == clipCount` and equal to
      `Track::getClips().size()`; `sampleFile` present only on the two sample clips (a pattern or
      midi clip's key set is exactly `{"length", "position"}`, a sample clip's exactly
      `{"length", "position", "sampleFile"}`); the channels in index order 0-4 with `volume`
      1/0.5/0.33/1/0.2, `muted` (Lead), `solo` (Lead, set after loading with
      `Engine::mixer()->mixerChannel(2)->m_soloModel.setValue(true)`) and `sends` sorted by `to`
      (Drums' `to=4` send, listed first in the file, comes second in the summary); the key sets of
      the top-level object (`length`, `mixerChannels`, `tempo`, `timeSignature`, `tracks`), of a
      track, of a channel and of clips; and `tracks`/`clips`/`sends` are arrays even when empty
      (`testEmptyProjectStillGivesArrays()`, and the automation track's `"clips": []`).
      Output: the run above, `Totals: 7 passed, 0 failed`.
- [x] **`sampleFile` comes through exactly as the project stores it.** The file says
      `<sampleclip src="drums/kick01.ogg" …>`; the summary says `factorysample:drums/kick01.ogg`,
      and the same run asserts the serialized JSON contains `factorysample:drums/kick01.ogg`, no
      `/home/` and not even the project's own file name. A sample that cannot be found
      (`drums/definitely_not_there.ogg`) reaches the summary with an empty `sampleFile` - the
      loader's "Sample not found: …" line on stderr in the standalone run above is that case.
- [x] **`nullptr` and the empty project.** `testNullSongGivesEmptyObject()` compares
      `projectSummary(nullptr)` to `QJsonObject()`. `testEmptyProjectStillGivesArrays()` loads a
      project with `<trackcontainer … type="song"/>` and asserts `"tracks": []`, `length` 0, and
      exactly one mixer channel - index 0, `Master`, volume 1, `muted`/`solo` false, `"sends": []`.
- [x] **Identical twice, and nothing changed.** `testRepeatableAndReadOnly()` marks the song
      modified (`Engine::getSong()->setModified()`, so clearing it would show), then calls the
      summary twice: `QCOMPARE(first, second)` and `QCOMPARE(QJsonDocument(first).toJson(),
      QJsonDocument(second).toJson())` (byte-identical), `isModified()` still true, and
      `QCOMPARE(engineState(), stateBefore)` - `engineState()` writes out the song's modified
      flag, length, tempo and time signature, every track with name, type, mute, solo, mixer
      channel and clip count, every clip's position, length and `sampleFile`, every mixer channel's
      index, name, volume, mute, solo and send count, and every send's sender, target and amount.
      Sizes and values both, so an added or removed clip or channel shows up too.
- [x] **Build warning-free and every unit test passes.** The clean build above has no `warning:`
      line at all and ctest reports `100% tests passed, 0 tests failed out of 16`.

### Observations (no change outside the scope needed - no `PROPOSE:`)

- The task file's Files and Git sections name `TASKS/WP-1013-project-summary.md`; the runner
  installed this package as `TASKS/WP-1013-projectsummary-loaded-song-as.md`. That installed file
  is committed unchanged except for this handoff report.
- `Track::Type::Automation` is **5**, not 3 - the enum is `Instrument, Pattern, Sample, Event,
  Video, Automation, HiddenAutomation`. A test project that writes `type="3"` silently gets no
  track at all, because `Track::create()` returns `nullptr` for `Event` (exactly as the task file
  says), so the automation track in `sessionProjectXml()` is `type="5"`.
- The "a loaded pattern track lists one extra empty clip" fact did not reproduce here: a pattern
  track hand-written into a project, and a pattern track built through the model, saved and loaded
  again, both listed exactly the clips the file had (53 in the test project). The implementation
  and the test take the rule the task file gives with it - the summary reports exactly what
  `Track::getClips()` gives, and the test asserts `clipCount == clips.size() ==
  Track::getClips().size()` so an extra clip would be listed, not filtered.
- Loading the test project writes `Sample not found: drums/definitely_not_there.ogg` to stderr -
  that is `Song::loadProject()`'s error report for the missing-sample case the summary has to
  carry, not a test failure.
- The mixer hole behaved exactly as the task file describes: skipping `num="3"` gives
  `numChannels() == 5` with index 3 named `Channel 3`, volume 1 and no sends.

### Git

Branch `wp-1013-project-summary` from the integration base HEAD (`e3ecd62e5`), one commit
`WP-1013: projectSummary - the session as one JSON object`, staged by explicit path. Not pushed,
not merged.
