---
id: WP-1024
title: addNoteTrack() - a plain list of notes in seconds becomes one instrument track with one MIDI clip
phase: A
status: ready
depends_on: [WP-1031]
estimate_agent_hours: 1.0
human_review: none
touches: [include/NoteImport.h, src/core/NoteImport.cpp, src/core/CMakeLists.txt, tests/src/core/NoteImportTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Section 3 ("audio to MIDI") ends with notes in seconds: `readMidiNotes()` (`include/MidiFileReader.h`, already on
`main`) returns a `std::vector<MidiFileNote>` - `start` and `length` in seconds, `key` a MIDI key number, `velocity`
0-1 - and a transcription produces the same shape. Nothing can put such a list into a song yet. This package adds the
writing half: one call appends exactly one instrument track (TripleOscillator) holding exactly one MIDI clip with all
the notes, on its own new mixer channel, exactly like `addStemTracks()` (WP-1004) does for sample tracks. No
transcription, no sidecar, no CLI, no GUI, no `.sy`/sidecar file: a later package calls this from the GUI.
Existing code this package reuses (read it first, do not reimplement it): `MidiFileNote`
(`include/MidiFileReader.h`), `Track::create` (`include/Track.h`, `src/tracks/Track.cpp`), `InstrumentTrack`
(`src/tracks/InstrumentTrack.cpp`: `loadInstrument`, `createClip`, `mixerChannelModel`, `baseNote`), `MidiClip` and
`MidiClip::addNote` (`src/tracks/MidiClip.cpp`), `Note` and the key constants `NumKeys` / `DefaultKey`
(`include/Note.h`), `Mixer::createChannel` / `Mixer::mixerChannel` (`include/Mixer.h`), `TimePos`
(`include/TimePos.h`), and the engine set-up of `tests/src/core/StemImportTest.cpp` (`Engine::init(true)` in
`initTestCase`, `Engine::destroy()` in `cleanupTestCase`).

Pitfalls, all verified by running LMMS in this tree:

1. `InstrumentTrack`'s mixer-channel model gets its range `0..numChannels()-1` when the track is CONSTRUCTED, and
   without the GUI nothing widens it later. A channel created after the track is out of range and
   `mixerChannelModel()->setValue(channel)` silently clamps to 0 (master) - same trap as in WP-1004. Create the
   channel BEFORE the track.
2. `InstrumentTrack::loadInstrument(name)` matches the plugin's registration name case-sensitively, and a plugin that
   is not found is replaced by a `DummyInstrument` without any error. The TripleOscillator name is exactly
   `tripleoscillator` (lowercase). `loadInstrument` also RENAMES the track to the plugin's display name, so
   `track->setName(name)` has to come after it.
3. `MidiClip::addNote(note, _quant_pos)` with `_quant_pos == true` dereferences `gui::getGUI()->pianoRoll()`
   (`src/tracks/MidiClip.cpp:183`) - headless that is a null dereference. Pass `false`; the positions are already the
   ticks you computed.
4. A test binary does not find the plugins on its own, and a plugin resolves its lmms symbols in the executable it is
   loaded into. Measured in this tree, in a plain test binary:
   `Cannot load library <build>/plugins/libtripleoscillator.so: undefined symbol: _ZTIN4lmms3gui14InstrumentViewE` -
   the plugin is then simply missing, and `loadInstrument("tripleoscillator")` yields a `DummyInstrument`. Therefore
   this package makes two test-infrastructure changes, both required:
   - `tests/CMakeLists.txt`: inside the existing `foreach(LMMS_TEST_SRC IN LISTS LMMS_TESTS)` loop, give every test
     target the same symbol export the lmms executable has:
     `set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)` (the `lmms` target gets exactly this via
     `src/CMakeLists.txt`). It must apply to EVERY test target, not only to yours.
   - in `initTestCase`, before `Engine::init(true)`:
     `qputenv("LMMS_PLUGIN_DIR", (QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());`
     (`src/core/PluginFactory.cpp:64-92` only looks for `plugins` next to the executable; a test binary sits in
     `<build>/tests`, the plugins are in `<build>/plugins`).
   With both, `libtripleoscillator.so` loads and `instrument()->descriptor()->name` is `tripleoscillator` in a
   GUI-less QtTest run - verified in this tree.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/NoteImport.h` (new) - the function below, in `namespace lmms`, include guard `LMMS_NOTE_IMPORT_H`, GPL
  header like `include/StemImport.h`. Forward-declare `class Song;` and `struct MidiFileNote;`, include
  `"lmms_export.h"` and `<vector>`/`<QString>`.
- `src/core/NoteImport.cpp` (new) - the implementation.
- `src/core/CMakeLists.txt` - one added line `	core/NoteImport.cpp` in `set(LMMS_SRCS ...)`, at its sorted position
  (after `	core/Note.cpp`, before whatever line follows it there).
- `tests/src/core/NoteImportTest.cpp` (new) - QtTest class `NoteImportTest`, `QTEST_GUILESS_MAIN(NoteImportTest)`;
  anything written goes into a `QTemporaryDir` (never a fixed path).
- `tests/CMakeLists.txt` - one added line `	src/core/NoteImportTest.cpp` inside `set(LMMS_TESTS ...)`, at its sorted
  position (after `	src/core/MidiFileReaderTest.cpp`, before whatever line follows it there), PLUS the
  `set_target_properties(... ENABLE_EXPORTS ON)` line described in pitfall 4, inside the existing `foreach` loop.
  Comment and blank lines next to that line are allowed and do not count - what matters is that the property line is
  inside the loop, so it reaches every test target. Both files stay otherwise as they are: additions only, no line
  deleted, moved or reworded.
(+ `TASKS/WP-1024-addnotetrack-notes-become-instrument.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {
class Song;
struct MidiFileNote;
LMMS_EXPORT bool addNoteTrack(const std::vector<MidiFileNote>& notes,
	const QString& name, Song* song, QString* error = nullptr);
}
```
Needs an initialized engine. `notes` is used as given: neither sorted nor merged nor deduplicated, and `channel` is
ignored whatever it holds - a note with `channel` 9 is written exactly like the same note with `channel` 0 (an LMMS
note has no MIDI channel, and nothing here uses that field). The note order inside the clip is LMMS's own
(`MidiClip::addNote` keeps the note vector sorted by position up, then key down - do not re-sort, do not hand-write the
vector).

### Validation - exact strings, exact order, nothing added on failure
Check the name first, then the empty list, then the notes (the exact walk is spelled out under the table); refuse at
the first problem found and return `false` with `*error` holding that message (when `error` is not null). When nothing
is refused, return `true`, and `*error` is not touched on success. A refused call adds NO channel, NO track and NO clip and changes nothing else: no existing
track, clip or channel, and not the tempo.

| # | condition | `*error` |
|---|---|---|
| 1 | `name.isEmpty()` | `track name must not be empty` |
| 2 | `notes.empty()` | `no notes to add` |
| 3 | `!std::isfinite(note.start) \|\| note.start < 0.0` | `note N: start must be a finite number of seconds at least 0` |
| 4 | `!std::isfinite(note.length) \|\| note.length < 0.0` | `note N: length must be a finite number of seconds at least 0` |
| 5 | `note.key < 0 \|\| note.key >= NumKeys` | `note N: key must be between 0 and 127` |
| 6 | `!std::isfinite(note.velocity) \|\| note.velocity < 0.0 \|\| note.velocity > 1.0` | `note N: velocity must be a finite number between 0 and 1` |
| 7 | the note ends after tick 2000000000 (see below) | `note N is too far into the song` |

The order is exact: row 1, then row 2, then walk `notes` in index order and apply rows 3, 4, 5, 6, 7 to EACH note in
that order, stopping at the first failure. The message is the first failing row of the first note that has any problem,
never the first row that happens to fail somewhere: an earlier note's row 7 beats a later note's row 3, and note 1's
row 5 beats note 2's row 3. `N` is the 1-based index inside `notes` (so the first note is `note 1`). Every condition of
rows 3, 4 and 6 has to be there - a negative value, a NaN and a `+infinity` value each refuse with that row's own
message (`std::isfinite`, not `std::isnan`: `+inf` is a bad start/length/velocity, not a "too far into the song" note).

Row 7: `tps` is hundreds of ticks per second, so seconds that look harmless leave the tick range. A note may end at most
at tick 2000000000: `position + length`, both in whole ticks and the length AFTER the minimum-one-tick adjustment
below, must not exceed 2000000000 (an end of exactly 2000000000 is accepted, 2000000001 is refused; position 2000000000
with `length 0.0` is refused, because the length becomes 1). Position and length may each be in range while their sum
is far beyond `tick_t`: at 120 bpm `{15625000.0, 15625000.0}` is 1500000000 + 1500000000 ticks and is refused - add them
in 64 bits (`long long`), never in `tick_t` or `int`. The limit is below `tick_t`'s own maximum (2147483647) on
purpose: the clip rounds its length up to whole bars and that must not overflow. Rows 3 to 6 of a note come before its
row 7: `{1e8, 0.25, 60, 1.5}` is a velocity error. Range-check the seconds BEFORE
converting them, so that ANY finite value - e.g. `1e300` - is refused; never pass an out-of-range value to
`std::llround` (its result there is undefined: measured `LLONG_MAX` for `1e300 * tps` in this tree, whose low 32 bits
are -1, a tick value that survives a check made after the conversion).
Read and convert EVERY note before creating anything, so a note at the end of the list can never leave a half-built
track behind. `error == nullptr` is legal (the default) and must not crash.

### Seconds to ticks - exact
With `tps = double(DefaultTicksPerBar) * double(song->getTempo()) / 240.0` - the same relation
`Engine::framesPerTick()` uses - and the tempo the song has WHEN THE FUNCTION IS CALLED:
- `position = llround(note.start * tps)`, `length = llround(note.length * tps)`: the nearest tick, an exact half going
  AWAY FROM zero. Use `std::llround`; no truncation (no `static_cast` of the product), no `std::nearbyint` (it rounds
  a half to even) and no `std::floor`/`std::ceil`. Measured: at 120 bpm `tps` is 96 ticks/s, so 0.5 s is 48 ticks and
  0.25 s is 24; at 100 bpm `tps` is 80, so
  0.5 s is 40 and 0.25 s is 20; at 200 bpm `tps` is 160, so 0.015625 s is exactly 2.5 ticks and becomes 3.
- a length of less than one whole tick is still a note: the length becomes `1` (so `length 0.0` gives a 1-tick note).
- the arithmetic is floating point: at 121 bpm `tps` is 96.8, so 10 s is 968 ticks and 5 s is 484 (integer arithmetic
  would give 960 and 480).
- the time signature plays no part: use the constant `DefaultTicksPerBar` (192), never `TimePos::ticksPerBar()`, which
  is 144 in 3/4. At 120 bpm 0.5 s is 48 ticks in 3/4 as well. (The clip length rule below is LMMS's own and does use
  the song's bars; the numbers given there are for 4/4.)
- the tempo itself is never changed.

### Keys and velocity - exact
- The MIDI key number IS the LMMS key number: the key goes into `Note` unchanged, nothing is transposed, because a
  track created by `Track::create` keeps the default base note (`DefaultKey` == 69 == A4 == 440 Hz, `include/Note.h`),
  which is MIDI key 69. So key 0 stays 0, 69 stays 69, 127 stays 127 (measured: `track->baseNote()` is 69).
- The note volume is the velocity as a percentage of the default note volume: `volume = llround(note.velocity * 100)`,
  so 1.0 -> 100, 0.5 -> 50, 0.0 -> 0, 1/127 -> 1. Each note keeps its own volume.

### What is added, in this exact order
1. `Engine::mixer()->createChannel()`; its `m_name` becomes `name`. It keeps `createChannel`'s default routing:
   exactly one send, to master (channel 0), amount 1.0, volume 1.0, unmuted.
2. `Track::create(Track::Type::Instrument, song)` - appended after the existing tracks - and
   `track->mixerChannelModel()->setValue(<that channel index>)`.
3. `track->loadInstrument(QStringLiteral("tripleoscillator"))`, THEN `track->setName(name)` (pitfall 2).
4. `track->createClip(TimePos(0))` - exactly one clip, position 0 - and for every note, in `notes` order,
   `clip->addNote(Note(TimePos(length ticks), TimePos(position ticks), key, volume), false)`.
The clip keeps auto-resize, so its length is whole bars covering the last note end, at least one bar:
`TimePos(max(192, largest note end)).nextFullBar() * 192` (measured: notes ending at 72 ticks -> clip length 192;
a note ending at 240 ticks -> 384).
Calling the function twice adds a second full set (its own new channel, its own new track), even with the same `name`.
The whole thing survives an `lmms` resave: after `saveProjectFile()` and `loadProject()` the track is still named
`name`, still plays TripleOscillator (`instrument()->descriptor()->name` == `tripleoscillator`) and its clip still
holds the same notes with the same position, length, key and volume.

## Acceptance criteria
- [x] One call adds exactly one instrument track named `name` after the existing tracks, exactly one clip at position
      0 on it, and exactly one new mixer channel named `name` with one send to master; the track's
      `mixerChannelModel()->value()` is that new channel's index (not 0).
- [x] The track's instrument is really TripleOscillator: `track->instrument()->descriptor()->name` is
      `tripleoscillator` (a `DummyInstrument` means pitfall 2/4 is not solved).
- [x] Seconds -> ticks at the song's tempo by `std::llround`, an exact half away from zero, minimum length 1 tick, at
      120, 100 and 200 bpm as measured above; clip length 192 for notes ending at 72 ticks, 384 for a note ending at
      240 ticks.
- [x] Keys unchanged (0, 69, 127 kept; `baseNote()` 69) and `llround(velocity * 100)` as note volume
      (1.0 -> 100, 0.0 -> 0, 0.5 -> 50, 1/127 -> 1).
- [x] Every rejection gives exactly the string above: the first failing row of the first bad note, notes walked in
      index order, 1-based note index. Every condition of rows 3, 4 and 6 refuses (a negative value, a NaN and `+inf`),
      and so does any huge finite value such as `1e300`. A refusal adds no track, no clip and no channel and leaves the
      tempo as it is, even when only the LAST note of the list is bad; with `error == nullptr` it still refuses and
      does not crash.
- [x] Existing tracks, clips and channels keep their identity, name and clips; tempo unchanged; two calls add two
      sets.
- [x] After `saveProjectFile()` + `loadProject()` the track, its instrument and its notes are unchanged.
- [x] Build warning-free and every unit test passes (`bash "$KIT/loop/tools/lz_build.sh" "$PWD" --test`, where `$KIT`
      is the agent-build-kit directory the runner gives you - the same script the acceptance run uses), including
      `NoteImportTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI, no GUI file, no plugin, no change to `Song`, `Track`,
  `InstrumentTrack`, `MidiClip`, `Note`, `Mixer`, `MidiFileReader` or any other existing class.
- No `docs/`/`spec/` change and no ADR in this package: the doc comment in `include/NoteImport.h` is the
  documentation, and the observable behaviour only becomes user-visible with the later CLI/GUI package.
- No transcription, no audio analysis, no sidecar, no `.sy`/`.mid` reading here (`readMidiNotes()` is already on
  `main`; this function takes the list, not a file), no MIDI export, no "quantize notes", no note sorting, no
  per-note channel/panning/detuning control, no tempo detection, no GUI action, no undo/journal checkpoints.
- No new dependency, no network.

## Git
- Branch `wp-1024-note-import` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1024: addNoteTrack - notes in seconds as one instrument track
  with one MIDI clip`. Stage explicit paths only (never `git add -A`). Include
  `TASKS/WP-1024-addnotetrack-notes-become-instrument.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was written
- `include/NoteImport.h`, `src/core/NoteImport.cpp` - `addNoteTrack()` exactly as in the spec: name / empty list /
  per-note rows 3-7 in index order, seconds -> ticks with `std::llround` at the tempo of the call (minimum 1 tick),
  key unchanged, `llround(velocity * 100)` as the volume, then channel -> track -> `loadInstrument` -> `setName` ->
  one clip -> `addNote(..., false)`.
- Row 7 is range-checked on the SECONDS before they are converted (a margin of 8 ticks over the limit, which is
  nowhere near the rounding error of those products), so `1e300` is refused and never reaches `std::llround`; the
  exact `position + length` check is then done in `long long`.
- Test infrastructure per pitfall 4: `ENABLE_EXPORTS ON` for every test target inside the existing `foreach` loop in
  `tests/CMakeLists.txt`, and `LMMS_PLUGIN_DIR` next to the test executable in `initTestCase`.
- Note on the two one-line list additions: both were placed at their sorted position, so `src/core/NoteImportTest.cpp`
  went after `src/core/MixerCreateChannelTest.cpp` (the line the sorted list has after `MidiFileReaderTest.cpp`), and
  `core/NoteImport.cpp` after `core/Note.cpp`. Additions only - no line deleted, moved or reworded.

### Build - warning-free
```
$ export QT_QPA_PLATFORM=offscreen
$ B=<workspace>/par/WP-1024-addnotetrack-notes-become-instrument/build/lzb.7upIJD
$ bash <kit>/loop/tools/lz_build.sh "<workspace>/par/WP-1024-addnotetrack-notes-become-instrument" --test --out "$B"; echo "exit=$?"
<workspace>/par/WP-1024-addnotetrack-notes-become-instrument/build/lzb.7upIJD
exit=0
$ grep -c "warning:" "$B/lz_build.log"
0
```
That is the final run, reusing the build dir of the first one (`--out`). For the record, the two earlier runs of the
same command: the first configured and compiled the whole tree in a fresh dir and failed only on compile errors in my
own new test file (a `QCOMPARE` with a braced-init-list argument, an incomplete `lmms::Instrument`), the second failed
one test because my expectation named the wrong note index - not one error or failure in `NoteImport.cpp`. Neither
run produced a single compiler warning.

### All unit tests pass
```
$ bash <kit>/loop/tools/lz_build.sh "<workspace>/par/WP-1024-addnotetrack-notes-become-instrument" --test --out "$B"
...
 1/36 Test #21: NoteImportTest ...................   Passed    0.65 sec
...
100% tests passed, 0 tests failed out of 36
```

### NoteImportTest itself
```
$ QT_QPA_PLATFORM=offscreen "$B/tests/NoteImportTest"
********* Start testing of NoteImportTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : NoteImportTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : NoteImportTest::initTestCase()
PASS   : NoteImportTest::oneCallAddsOneTrackOneClipOneChannel()
PASS   : NoteImportTest::secondsToTicks()
PASS   : NoteImportTest::keysAndVolumes()
PASS   : NoteImportTest::rejections()
PASS   : NoteImportTest::noteEndLimit()
PASS   : NoteImportTest::refusalChangesNothing()
PASS   : NoteImportTest::twoCallsAddTwoSets()
PASS   : NoteImportTest::survivesResave()
PASS   : NoteImportTest::cleanupTestCase()
Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 554ms
```
Pitfall 4 is really solved, not worked around: `oneCallAddsOneTrackOneClipOneChannel` and `survivesResave` both
compare `track->instrument()->descriptor()->name` to `tripleoscillator`, and both pass - a `DummyInstrument` would
fail them.

### Acceptance criteria, criterion by criterion
1. **one track / one clip / one channel** - `oneCallAddsOneTrackOneClipOneChannel`: the new track is the last of
   `song->tracks()`, `type()` is `Instrument`, `name()` is the given name, `numOfClips()` is 1, its
   `startPosition()` is 0, exactly one mixer channel was added (`numChannels()` + 1) named after the track with
   `m_sends.size() == 1`, `receiverIndex() == 0`, `amount()->value() == 1.0f`, `m_volumeModel.value() == 1.0f`,
   `m_muteModel.value() == false`, and `mixerChannelModel()->value()` is that new index with
   `QVERIFY(... != 0)`. On success `*error` is not touched (it still holds the sentinel `untouched` the test put in).
2. **really TripleOscillator** - `descriptor()->name == "tripleoscillator"` in `oneCallAddsOneTrackOneClipOneChannel`
   and again after the resave in `survivesResave`; `baseNote()` is 69 in both.
3. **seconds -> ticks** - `secondsToTicks` walks a table: 120 bpm 0.5 s -> 48, 0.25 s -> 24; 100 bpm -> 40 and 20;
   200 bpm 0.015625 s -> 3 (an exact half away from zero, which `std::nearbyint` would have made 2); `length 0.0` and
   `0.001 s` -> 1 tick; 121 bpm 10 s -> 968 and 5 s -> 484. The tempo is compared before and after each case.
   3/4: 0.5 s is still 48 ticks. Clip length: notes ending at 72 ticks -> 192, a note ending at 240 ticks -> 384.
4. **keys and velocity** - `keysAndVolumes`: keys 0, 69, 127 come back unchanged (and `baseNote()` is 69), velocities
   1.0 -> 100, 0.0 -> 0, 0.5 -> 50, 1/127 -> 1, each note its own volume. The `channel` field is ignored: the first
   note is passed with `channel` 9 and written like any other.
5. **every rejection** - `rejections` is a table of 23 cases, each compared with `QCOMPARE(error, ...)` to the exact
   string: empty name, empty list, rows 3, 4 and 6 with a negative value, a NaN and a `+infinity` each, key -1 and
   128, `+inf` start/length, `1e300` start and `1e300` length, the 15625000 s + 15625000 s sum, and the order cases
   (`{1e8, 0.25, 60, 1.5}` gives the velocity message, an earlier note's row 7 beats a later note's row 3, note 1's
   row 5 beats note 2's row 3, and only the last note bad names `note 3`). `noteEndLimit` accepts an end of exactly
   2000000000 ticks (125 bpm: `19999999.99 s` + `0.01 s` -> 1999999999 + 1) and refuses
   `20000000.0 s, length 0.0` - position 2000000000 plus the 1-tick minimum. With `error == nullptr` the call still
   refuses and does not crash.
6. **nothing else changes** - `refusalChangesNothing` snapshots every track pointer, per-track clip count, every
   channel name, the channel count and the tempo, refuses a list whose only problem is the last note, and compares
   all of it back. `twoCallsAddTwoSets`: two calls with the same name add two tracks, each with its own new channel
   (`before.channelCount + 0` and `+ 1`) and its own clip, and the existing track pointers and clip counts are
   unchanged.
7. **survives a resave** - `survivesResave`: `saveProjectFile()` + `loadProject()` in a `QTemporaryDir`, then the
   track by name, `descriptor()->name == "tripleoscillator"`, `baseNote()` 69, one clip at position 0, and its notes
   equal to the ones written before the save (position, length, key, volume; the note order inside the clip is LMMS's
   own, so the test compares the set).
8. **build warning-free, all tests pass** - the outputs above: `grep -c "warning:"` = 0 and
   `100% tests passed, 0 tests failed out of 36`, with `NoteImportTest` among them.

### Git
Branch `wp-1024-note-import` from the integration base HEAD, one commit
`WP-1024: addNoteTrack - notes in seconds as one instrument track with one MIDI clip`, staging exactly the 5 source
files plus this task file. Not pushed, not merged. `git status` after the commit is clean.

### Out of scope
Nothing outside the 5 files was touched: no CLI, no GUI, no change to `Song`, `Track`, `InstrumentTrack`, `MidiClip`,
`Note`, `Mixer` or `MidiFileReader`. No `PROPOSE:` note needed.

