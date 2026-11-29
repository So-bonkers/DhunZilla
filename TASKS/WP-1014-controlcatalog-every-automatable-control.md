---
id: WP-1014
title: controlCatalogJson() - every automatable control of the song, its tracks and the mixer as one JSON list
phase: A
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/ControlCatalog.h, src/core/ControlCatalog.cpp, src/core/CMakeLists.txt, tests/src/core/ControlCatalogTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §4b ("Action catalog", the copilot's second part): every LMMS control is an `AutomatableModel`
carrying a display name, a range and a value, so the catalog the copilot answers from is *generated*, not
hand-written. This package is the first brick: one core function that walks the models of the song, of every track
and of every mixer channel and returns them as one JSON array. Nothing consumes it yet - no CLI, no GUI, no LLM call.
Later packages add the FX/instrument parameters, the copilot panel and the "act" side on top of it.

Existing code this package reuses (read it first, do not reimplement it): `Model` and `AutomatableModel`
(`include/Model.h`, `include/AutomatableModel.h` - `displayName()`, `minValue<T>()`, `maxValue<T>()`, `step<T>()`,
`value<T>()`, `initValue<T>()`), `FloatModel` / `IntModel` / `BoolModel` / `ComboBoxModel`
(`include/FloatModel.h`, `include/IntModel.h`, `include/BoolModel.h`, `include/ComboBoxModel.h`),
`Song::tracks()` (`include/Song.h`), `Track::name()` (`include/Track.h`), `Mixer::numChannels()` /
`Mixer::mixerChannel()` and `MixerChannel::m_name` / `m_volumeModel` / `m_muteModel` / `m_soloModel`
(`include/Mixer.h`); the test set-up of `tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in
`initTestCase`, `Engine::destroy()` in `cleanupTestCase`).

What actually exists headless (measured on `main`, verify against the code yourself):
- The song owns exactly three automatable models: `Tempo` (int, 10..999, step 1), `Master volume`
  (int, 0..200, step 1) and `Master pitch` (int, -12..12, step 1). A fresh headless song has tempo 140, master
  volume 100, master pitch 0. The time-signature control is a `MeterModel`, which is **not** an
  `AutomatableModel` - it is therefore not in the catalog, and you must not add it.
- A sample track owns, in this order: `Mute` (bool), `Solo` (bool), `Volume` (float, 0..200, step 0.1),
  `Panning` (float, -100..100, step 0.1), `Mixer channel` (int, 0..numChannels-1). An instrument track owns more
  (`Base note`, `First note`, `Last note`, `Pitch`, `Pitch range`, `Master pitch`, ...) - same rule, same order:
  the models its base class creates come first, then the ones its own constructor creates.
- Each mixer channel has `m_volumeModel` (float, 0..2, step 0.001, default 1), `m_muteModel` and `m_soloModel`
  (bool). `MixerChannel` is a `ThreadableJob`, **not** a `Model`, so those three models are not children of the
  song - walk them explicitly through `Engine::mixer()`.
- A clip's models (`SampleClip`'s gain etc.), and everything inside an instrument or plugin, are children of a
  child, not of the track: the walk does not recurse, so they are not in the catalog.
- `ComboBoxModel::itemText(i)` / `size()` give the option texts; `addItem` re-ranges the model to 0..`size()`-1, so
  a combo with no items still holds the range 0..0 it was constructed with. `TempoSyncKnobModel` is a `FloatModel`
  subclass. A `BoolModel` is an `IntModel` over false..true built with step 1.
- Two quirks of LMMS you must reproduce instead of "fixing":
  1. `AutomatableModel::loadSettings()` calls `setInitValue()`, so right after a project load the *initial* value
     is the value the file held: in the catalog `default` then equals `value`. It only differs for a control the
     session moved afterwards.
  2. A mixer control's `displayName()` is set once when the channel is created - `Master>Volume` for channel 0,
     `Channel 1>Volume` for channel 1 - and LMMS never updates it when the channel is renamed. So a channel named
     `Vocals` is listed with `"owner": "Vocals"` and `"name": "Channel 1>Volume"`.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/ControlCatalog.h` (new) - the function below, in `namespace lmms`, include guard `LMMS_CONTROL_CATALOG_H`,
  GPL header like `include/StemBundle.h`. Forward-declare `class Song;`, include `"lmms_export.h"` and `<QString>`.
- `src/core/ControlCatalog.cpp` (new) - the implementation. No GUI header may be included here.
- `src/core/CMakeLists.txt` - ONE added line `	core/ControlCatalog.cpp`, keeping that list in its existing sorted
  order. Add nothing else, change nothing else.
- `tests/src/core/ControlCatalogTest.cpp` (new) - QtTest class `ControlCatalogTest`,
  `QTEST_GUILESS_MAIN( ControlCatalogTest )`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/ControlCatalogTest.cpp`, keeping that list in its existing
  sorted order.
(+ `TASKS/WP-1014-controlcatalog-every-automatable-control.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {
class Song;
LMMS_EXPORT QString controlCatalogJson( Song* song );
}
```
Needs an initialized engine (`Engine::init(true)`) because the mixer is reached through `Engine::mixer()`.
Returns the catalog as **one line** of compact JSON (`QJsonDocument::toJson( QJsonDocument::Compact )`): a JSON
array with no newline anywhere in the text. Equivalently, for the returned `text`:
`text == QString::fromUtf8( QJsonDocument::fromJson( text.toUtf8() ).toJson( QJsonDocument::Compact ) )`.
The array is `[]` **only** when `song` is null. A song with no tracks is not special: it still lists the song's
three controls and three controls per mixer channel - six entries with only Master. The catalog is returned, never
printed: no output stream, no logging.

### The walk (normative order)
1. the automatable **direct** children of `song` (`QObject::children()` order, i.e. construction order),
2. then, for each track of `song->tracks()` in that order, the automatable direct children of that track,
3. then, for each mixer channel index `0 .. Engine::mixer()->numChannels() - 1`, exactly three entries in this
   order: `m_volumeModel`, `m_muteModel`, `m_soloModel`. (Note: that is not their `children()` order, which is
   mute, solo, volume.)
A "direct child" means an entry of `owner->children()` that casts to `AutomatableModel` with `qobject_cast`: never
recurse into a grandchild, so clip, instrument, plugin and FX models stay out. Step 1 walks the **song object's**
children, not a fixed list of three names: an `AutomatableModel` created as a direct child of the song is listed as
the entry right after `Master pitch` (it joins the children at the end), and is gone again once it is deleted.
Skip a null owner and a null mixer (neither can be produced from a test; it is only there so the walk cannot crash).

### Each entry (normative keys and strings)
Every entry is a JSON object with exactly these keys and no others: `default`, `kind`, `max`, `min`, `name`,
`owner`, `scope`, `step`, `value` - plus `options` **only** when `kind` is `combo`.
- `scope` - the string `"song"` for the song's own models, `"track"` for a track's models, `"mixer"` for a channel's.
- `owner` - `"song"` for scope `"song"`; the track's `name()` for scope `"track"` (so a renamed track re-owns its
  controls); the channel's `m_name` for scope `"mixer"`. Take the name as it is - LMMS gives every track and every
  channel a name, and the checks only exercise named tracks and channels.
- `name` - `model->displayName()` verbatim, including when it is empty (a model with no display name is still
  listed, with `"name": ""`). Do not skip it, do not invent a name.
- `kind` - exactly one of `"float"`, `"int"`, `"bool"`, `"combo"`, decided by `qobject_cast` **in that order**:
  `ComboBoxModel*` first, then `BoolModel*`, then `IntModel*`, then `FloatModel*`. The order matters: a
  `ComboBoxModel` is an `IntModel`, and `TempoSyncKnobModel` (and every other `FloatModel` subclass) must come out
  as `"float"`. Do not use LMMS's visitor `dynamicCast<>`, which matches the exact type only.
- `min`, `max`, `step`, `value`, `default` - the model's own numbers: `minValue`, `maxValue`, `step`, `value`,
  `initValue`, each read as the type of the kind. `default` is the model's **initial** value, never the current
  value. The JSON type follows the kind:
  - `"bool"` - all five are JSON **booleans**, never numbers: `min` `false`, `max` `true`, `step` `true` (a
    `BoolModel` is built with step 1, reported as a boolean like its other numbers), `value` and `default` the
    current and the initial state.
  - `"int"` and `"combo"` - JSON integers (`minValue<int>()` and so on). For a combo, `min` and `max` are the
    model's `minValue<int>()` / `maxValue<int>()`; that is 0 and `size() - 1` for a non-empty combo, and 0 and
    **0** for an empty one - never `-1`. (`ComboBoxModel::addItem` re-ranges the model to 0..`size()`-1; a combo
    with no items still holds the range 0..0 it was constructed with.)
  - `"float"` - JSON numbers (`minValue<float>()` and so on).
- every float number is rounded to 6 decimals - `min`, `max`, `step`, `value` and `default` alike. A `step` of
  `0.001f` must serialize as `0.001`, not as `0.0010000000474974513`; a `FloatModel( 0.1f, -0.1f, 0.7f,
  0.000001f )` reports `min` -0.1, `max` 0.7, `step` 0.000001, `value` 0.1 and `default` 0.1. Keep ints as ints.
- `options` - for a `combo` only: the option texts `itemText(0) .. itemText( size() - 1 )` in that order, as a JSON
  array; an empty combo gives `[]`.

### Read-only (normative)
The function creates, changes and deletes nothing: no `setValue`, no `setInitValue`, no reset, no model creation,
no re-parenting, no `Song`/`Track`/`Mixer` change. Two calls on an unchanged song return byte-identical text.
Reading the catalog must also leave every model alone as far as signals go: no `dataChanged` and no
`propertiesChanged` is emitted by any model while the function runs.

### Your own test (named cases required)
`tests/src/core/ControlCatalogTest.cpp` must contain slots named exactly
`song_then_tracks_then_mixer_in_order`, `combo_lists_its_options`, `clip_controls_are_not_in_the_catalog` and
`reading_the_catalog_changes_nothing`, and they must assert what their names say (a loaded or built-up song, not a
hard-coded copy of the expected string). Cover at least: the full entry order of a two-sample-track song with two
channels; a combo's `options`; that a clip created on a track adds no entry; and that calling the function twice
gives the same text without moving a value.

## Acceptance criteria
- [ ] For a project with two sample tracks (`Alpha`, `Beta`) and channels Master + one more, the catalog is, in
      order: `song/song/Tempo`, `song/song/Master volume`, `song/song/Master pitch`, then Alpha's `Mute`, `Solo`,
      `Volume`, `Panning`, `Mixer channel`, then Beta's five, then per channel `Volume`, `Mute`, `Solo`.
- [ ] The text is one line, compact: no newline anywhere in it, and re-parsing it and writing it back with
      `QJsonDocument::Compact` gives byte-identical text again.
- [ ] `[]` only for a null song - a project with no track is not empty: it gives the song's three controls plus
      three per mixer channel (six with Master alone).
- [ ] Every entry has exactly the nine keys above (`options` only for a combo), `scope`/`kind` from the allowed
      strings, and `default` = the model's initial value.
- [ ] A bool reports JSON booleans for all five numbers (`min` false, `max` true, `step` `true`); an int and a
      combo report JSON integers.
- [ ] A combo reports `kind` `"combo"`, `min` 0, `max` = options-1 and its option texts in item order; an empty
      combo reports `options` `[]` with `min` 0 and `max` 0 (not -1).
- [ ] A `TempoSyncKnobModel` reports `"float"`; a step of `0.001f` reports `0.001`; and
      `FloatModel( 0.1f, -0.1f, 0.7f, 0.000001f )` reports `min` -0.1, `max` 0.7, `step` 0.000001, `value` 0.1 and
      `default` 0.1.
- [ ] The song's entries are the song object's own models: an `IntModel` created as a child of the song appears as
      the entry right after `Master pitch`, and is gone again after it is deleted.
- [ ] A clip created on a track adds no entry; a null song gives `[]`.
- [ ] Reading the catalog changes nothing: two calls give byte-identical text, no value, initial value or model
      count changes, and no model emits `dataChanged` or `propertiesChanged`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `ControlCatalogTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI, no GUI, no widget, no change to `Song`, `Track`,
  `SampleTrack`, `InstrumentTrack`, `Mixer`, `MixerChannel`, `AutomatableModel` or any model class.
- No FX / instrument / plugin / clip parameters, no units, no "what is routable" info, no LLM or network call,
  no caching of the catalog (later packages).
- Do not "improve" the two LMMS quirks above (the re-based initial value after a load, the stale mixer display
  name): reproduce them.

## Git
- Branch `wp-1014-controlcatalog` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1014: controlCatalogJson - JSON catalog of every automatable control`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1014-controlcatalog-every-automatable-control.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was written - exactly the 5 files the spec names

| file | change |
|---|---|
| `include/ControlCatalog.h` | new; `LMMS_EXPORT QString controlCatalogJson( Song* song );` in `namespace lmms`, forward-declared `class Song;`, guard `LMMS_CONTROL_CATALOG_H`, GPL header like `StemBundle.h`, includes `"lmms_export.h"` and `<QString>` |
| `src/core/ControlCatalog.cpp` | new; the implementation - no GUI header is included |
| `src/core/CMakeLists.txt` | one added line, after `core/ConfigManager.cpp`, before `core/Controller.cpp` |
| `tests/src/core/ControlCatalogTest.cpp` | new; QtTest class `ControlCatalogTest`, `QTEST_GUILESS_MAIN`, projects written into a `QTemporaryDir` |
| `tests/CMakeLists.txt` | one added line after `src/core/AutomatableModelTest.cpp`, before `src/core/MathTest.cpp` |

```
$ git diff -- src/core/CMakeLists.txt tests/CMakeLists.txt
diff --git a/src/core/CMakeLists.txt b/src/core/CMakeLists.txt
index bcaf3a4ee..237732351 100644
--- a/src/core/CMakeLists.txt
+++ b/src/core/CMakeLists.txt
@@ -17,6 +17,7 @@ set(LMMS_SRCS
 	core/Clipboard.cpp
 	core/ComboBoxModel.cpp
 	core/ConfigManager.cpp
+	core/ControlCatalog.cpp
 	core/Controller.cpp
 	core/ControllerConnection.cpp
 	core/DataFile.cpp
diff --git a/tests/CMakeLists.txt b/tests/CMakeLists.txt
index cec9b78cb..ea0cad4d0 100644
--- a/tests/CMakeLists.txt
+++ b/tests/CMakeLists.txt
@@ -10,6 +10,7 @@ set(LMMS_TESTS
 	src/core/AudioBufferTest.cpp
 	src/core/AudioEngineTeardownTest.cpp
 	src/core/AutomatableModelTest.cpp
+	src/core/ControlCatalogTest.cpp
 	src/core/MathTest.cpp
 	src/core/ProjectSummaryTest.cpp
 	src/core/ProjectVersionTest.cpp
```

Nothing else was touched.

Implementation notes:
- The walk is exactly the specified one: `song->children()` (construction order - never a fixed
  list of names, so an `AutomatableModel` made as a direct child of the song joins right after
  `Master pitch` and leaves again when deleted), then every track of `song->tracks()` in order,
  then per channel of `Engine::mixer()` exactly `m_volumeModel`, `m_muteModel`, `m_soloModel`
  (not their `children()` order). `qobject_cast` on `QObject::children()` entries only - no
  recursion, so clip/instrument/plugin/FX models stay out. Null song gives `[]`; null owner and
  null mixer are skipped without crashing.
- Kind by `qobject_cast` in the order ComboBoxModel, BoolModel, IntModel, FloatModel - not
  LMMS's exact-type `dynamicCast<>`, so `TempoSyncKnobModel` comes out `"float"`.
- Numbers via the models' own `minValue`/`maxValue`/`step`/`value`/`initValue` read as the kind's
  type; a bool reports all five as JSON booleans (step included), int and combo as integers
  (an empty combo stays 0..0 - the model's own range), floats rounded with
  `qRound64( v * 1000000.0 ) / 1000000.0` so `0.001f` serializes as `0.001`.
- The two LMMS quirks are reproduced, not fixed: `default` is `initValue()` verbatim (so it
  equals `value` right after a load), and a renamed channel keeps its stale `displayName()`
  (`"owner": "Drums"`, `"name": "Channel 1>Volume"`).
- Read-only by construction: only getters are called; the function creates, changes and deletes
  nothing and never prints.

### Build - warning-free

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<workspace>/par/WP-1014-controlcatalog-every-automatable-control/build/lzb.aXu9KC
$ grep -c "warning:" $B/lz_build.log
0
$ grep -c "error:" $B/lz_build.log
0
```

(Rebuilds of the same tree reused the dir with `--out "$B"`, as in the run above.)

### Unit tests - ControlCatalogTest

```
$ "$B/tests/ControlCatalogTest"
********* Start testing of ControlCatalogTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : ControlCatalogTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : ControlCatalogTest::initTestCase()
PASS   : ControlCatalogTest::null_song_gives_an_empty_array()
PASS   : ControlCatalogTest::song_then_tracks_then_mixer_in_order()
PASS   : ControlCatalogTest::combo_lists_its_options()
PASS   : ControlCatalogTest::clip_controls_are_not_in_the_catalog()
PASS   : ControlCatalogTest::reading_the_catalog_changes_nothing()
PASS   : ControlCatalogTest::a_project_without_tracks_is_not_empty()
PASS   : ControlCatalogTest::cleanupTestCase()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 486ms
********* Finished testing of ControlCatalogTest *********
```

The four spec-named slots are `song_then_tracks_then_mixer_in_order`,
`combo_lists_its_options`, `clip_controls_are_not_in_the_catalog` and
`reading_the_catalog_changes_nothing`; the other two slots cover the null song and the
track-less project. Nothing is compared against a hard-coded copy of the output string: the
entry order is asserted as `scope|owner|name|kind` per entry, and every entry's five numbers
are compared against the live model it stands for (the test walks the same models itself).

### Acceptance criteria - how each is shown by the run above

- Two sample tracks (`Alpha`, `Beta`) + Master and `Drums`: the test compares the 19 entries
  against `song|song|Tempo|int`, `song|song|Master volume|int`, `song|song|Master pitch|int`,
  Alpha's `Mute`, `Solo`, `Volume`, `Panning`, `Mixer channel`, Beta's five, then per channel
  `Volume`, `Mute`, `Solo` - in that order.
- One line compact: the test asserts no `\n` in the text and
  `text == fromJson(text).toJson(Compact)` byte-for-byte (`song_then_tracks_then_mixer_in_order`).
- `[]` only for null (`null_song_gives_an_empty_array`); the track-less project gives 6 entries
  - song's three plus Master's three (`a_project_without_tracks_is_not_empty`).
- Exactly the nine keys per entry (ten with `options` for a combo), `scope`/`kind` from the
  allowed strings, `default` = `initValue()` (equal to `value` right after the load, and `0`
  while `value` is `1` for the combo that was moved).
- Bools report JSON booleans (`isBool()` for all five, min `false`, max `true`, step `true`);
  ints and combos report whole numbers from `minValue<int>()` and friends.
- Combo: `kind` `combo`, min 0, max = options-1, options in item order; the empty combo gives
  `options` `[]` with min 0 and max 0 (`combo_lists_its_options`).
- `TempoSyncKnobModel` reports `float`; the mixer volume step reads `0.001` and the text does
  not contain `0.00100000004`; `FloatModel( 0.1f, -0.1f, 0.7f, 0.000001f )` reports min -0.1,
  max 0.7, step 0.000001, value 0.1, default 0.1.
- The `IntModel` made as a child of the song is the entry right after `Master pitch` and the
  text is byte-identical to before it once deleted.
- A clip created on Alpha adds no entry - the test verifies the clip really owns an
  automatable model first - and a null song gives `[]`.
- Two calls give byte-identical text; a snapshot of every walked model's range, step, value
  and init value, the children counts and the modified flag are unchanged, and `dataChanged`
  and `propertiesChanged` counts stay 0 (`reading_the_catalog_changes_nothing`).

### Every unit test passes

```
$ for t in "$B"/tests/*Test; do QT_QPA_PLATFORM=offscreen "$t" | grep '^Totals:'; done
AiDataTest: Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 503ms
AiSidecarClientTest: Totals: 23 passed, 0 failed, 0 skipped, 0 blacklisted, 15893ms
ArrayVectorTest: Totals: 39 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
AudioBufferTest: Totals: 31 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
AudioEngineTeardownTest: Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted, 605ms
AutomatableModelTest: Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 479ms
AutomationTrackTest: Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 505ms
ControlCatalogTest: Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 487ms
MathTest: Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 0ms
ProjectSummaryTest: Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 496ms
ProjectVersionTest: Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
RelativePathsTest: Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
SampleTrackExportTest: Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 513ms
SongLoadTest: Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 501ms
StemBundleTest: Totals: 21 passed, 0 failed, 0 skipped, 0 blacklisted, 2ms
StemImportTest: Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 495ms
TimelineTest: Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 493ms
```

### Git

Branch `wp-1014-controlcatalog` from the integration base `a59d2c215`; one commit
`WP-1014: controlCatalogJson - JSON catalog of every automatable control` staging the five
source files plus this task file. Not pushed, not merged.
