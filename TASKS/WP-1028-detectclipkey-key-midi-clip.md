---
id: WP-1028
title: detectClipKey() - the musical key of a MIDI clip, mapped onto estimateKey and named
phase: C
status: ready
depends_on: [WP-1020]
estimate_agent_hours: 0.75
human_review: none
touches: [include/DetectClipKey.h, src/core/DetectClipKey.cpp, src/core/CMakeLists.txt, tests/src/core/DetectClipKeyTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

`dz/docs/PLAN.md` §3, row "Key / BPM detect on import" (T1): the app analyses the song and offers to mark the key
in the piano roll; the milestone "key and tempo in the GUI" starts with answering "what key is this clip in".
WP-1020 (`include/EstimateKey.h`, on `main`) already answers that for a plain `std::vector<KeyedNote>` by
Krumhansl-Kessler correlation, but nothing turns the notes of a real `MidiClip` into that vector, and nothing says
what the answer looks like to a user. That is this package: a pure adapter - clip in, key (or no key) out, plus a
display name such as `A minor`. No GUI, no CLI, no piano-roll marking, no song-level key: later packages put this
behind an action.

Existing code - read it first, do not reimplement or change any of it:
- `include/EstimateKey.h`: `KeyedNote{key, length}`, `KeyMode{Major, Minor}`, `KeyEstimate{tonic, mode, score,
  runnerUpTonic, runnerUpMode, runnerUpScore}` and
  `LMMS_EXPORT std::optional<KeyEstimate> estimateKey(const std::vector<KeyedNote>& notes);`. Its pitch classes are
  key numbers modulo 12 with **C in pitch class 0** (key 60 = C4 = tonic 0), notes of length 0 or less are skipped
  while the histogram is accumulated, and it returns `std::nullopt` when the 12 weights are all equal. That
  behaviour is WP-1020's; this package only feeds it.
- `include/MidiClip.h`: `notes()` (line 73) returns `const NoteVector &` (`std::vector<Note*>`); `type()` is
  `MidiClip::Type::BeatClip` / `MelodyClip`; `addStepNote()` and `checkType()` are in
  `src/tracks/MidiClip.cpp` (lines 280 and 418).
- `include/Note.h`: `key()` (line 219) is an `int` key number, `length()` (line 203) a `TimePos` of ticks,
  `type()` (line 124) is `Note::Type::Regular` or `Note::Type::Step`. `Key::C = 0`, `KeysPerOctave = 12`,
  `DefaultKey = 69` (A4), `NumKeys = 128`.
- The limits that a key number has in LMMS, and why none of them is a pitch-class limit - all verified in this
  tree: `Note::setKey` clamps to `0..NumKeys - 1` (`src/core/Note.cpp:128`) but the **constructor** clamps to
  `0..NumKeys`, i.e. up to 128 (`src/core/Note.cpp:45`), and `Note::loadSettings` assigns `m_key` directly as
  `std::max(tone + oct * 12, key attribute)` (`src/core/Note.cpp:209`), so a hand-edited project can hold a note
  above the MIDI range (never a negative one). `InstrumentTrack`'s base note model is the **A4 reference key**
  (range `0..NumKeys - 1`, default 69 - `src/tracks/InstrumentTrack.cpp:57`), it never transposes a clip's notes,
  and `Microtuner::keyToFreq` gives up (`return 0`) outside `0..NumKeys - 1` (`src/core/Microtuner.cpp:63`). Those
  decide which keys LMMS can *sound*; they do not change the pitch class a written key number belongs to.
- `include/Clip.h:52`: mute and solo are **clip-level** (`Clip::isMuted()`, `Clip::setMuted()`). There is no
  per-note mute anywhere on this base - no `mutedNotes()` in `MidiClip`.
- File style to follow: `include/EstimateKey.h` / `src/core/EstimateKey.cpp` (GPL header, `namespace lmms`, tabs,
  doc comments) and `include/Loudness1770.h`.

Pitfalls, measured on this base:
- `MidiClip::addNote(note)` - its second argument defaults to `true` - dereferences `gui::getGUI()->pianoRoll()`
  (`src/tracks/MidiClip.cpp:183`), which is null in a GUIless test: **crash**. Always call
  `clip->addNote(note, false)`.
- `addNote` keeps `notes()` sorted by `Note::lessThan` (position ascending, then key descending -
  `src/tracks/MidiClip.cpp:189`), so the order you added notes is not the order you read them back.
- `Note::length()` is a `TimePos`; `int(note->length())` is the tick count (192 ticks per bar, 12 ticks per step).
- A test that builds a clip needs the engine: `Engine::init(true)` in `initTestCase`, `Engine::destroy()` in
  `cleanupTestCase` (see `tests/src/tracks/AutomationTrackTest.cpp`), an instrument track
  (`new InstrumentTrack(Engine::getSong())`) and `new MidiClip(track)` - a `Clip` registers itself with its track.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/DetectClipKey.h` (new) - the three functions below, in `namespace lmms`, include guard
  `LMMS_DETECT_CLIP_KEY_H`, GPL header like `include/EstimateKey.h`. It needs `<optional>`, `<vector>`,
  `<QString>`, `"EstimateKey.h"` and `"lmms_export.h"`, and it forward-declares `class MidiClip;`.
- `src/core/DetectClipKey.cpp` (new) - the implementation; it includes `"MidiClip.h"` and `"Note.h"` there.
- `src/core/CMakeLists.txt` - ONE added line `	core/DetectClipKey.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is). Add nothing else, change nothing else.
- `tests/src/core/DetectClipKeyTest.cpp` (new) - QtTest class `DetectClipKeyTest`,
  `QTEST_GUILESS_MAIN(DetectClipKeyTest)`, fixtures built in the test (no project files, no data files).
- `tests/CMakeLists.txt` - ONE added line `	src/core/DetectClipKeyTest.cpp`, in that list's existing sorted
  position.
(+ `TASKS/WP-1028-detectclipkey-key-midi-clip.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

class MidiClip;

LMMS_EXPORT std::vector<KeyedNote> keyedNotesForClip(const MidiClip* clip);

LMMS_EXPORT std::optional<KeyEstimate> detectClipKey(const MidiClip* clip);

LMMS_EXPORT QString keyDisplayName(const KeyEstimate& estimate);

} // namespace lmms
```

### Step 1 - which notes count (`keyedNotesForClip`)
- `clip` may be null: the result is an empty vector, nothing is dereferenced and nothing crashes.
- The notes are taken from `clip->notes()`, in the order that vector has, and one `KeyedNote` is produced per note
  that counts: `key = note->key()`, `length = int(note->length())`. Nothing else is added, and the key number is
  **not** clamped, scaled or transposed.
- Exactly one thing is left out: notes with `note->type() == Note::Type::Step`. Those are the steps of a beat
  (drum) clip - `MidiClip::addStepNote()` always builds one at the default key 69 with length
  `DefaultTicksPerBar / 16` = 12 ticks, and `MidiClip::checkType()` calls a clip of nothing but step notes a
  `BeatClip` - so they carry no pitch information. A clip of nothing but step notes therefore maps to an empty
  vector.
- Everything else counts, and nothing else may be filtered: mute (`isMuted()`) and solo of the clip and of its
  track, selection, volume, panning, detuning, position, octave, repeated pitch classes, and notes whose length is
  0 or negative. A note of length 0 or less is handed over as it is (its real length, negative included) -
  `estimateKey` skips it while accumulating.
- Four cases worth naming because they look like reasons to skip a note and are not: a note whose `getVolume()` is
  0 (`volume_t`, the default is `DefaultVolume` = 100), a note the user has selected (`selected()` true, the others
  false), a note panned away from `PanningCenter` (`setPanning(PanningRight)`), and a note that carries detuning
  info (`hasDetuningInfo()`). All of them are counted like any other note, and the state of the note - the selection
  in particular - is left exactly as it was (step 6). There is no per-note mute on this base, so nothing can be
  filtered by one either. Measured: the A triad 69(192), 72(192), 76(192) with its 72 at volume 0, its 69 selected
  and its 76 panned hard right and detuned still maps to `69,192`, `72,192`, `76,192` and still answers
  **tonic 9 minor `+0.888553105`**; leaving the silent note out would answer tonic 9 major instead.
- Measured (`notes()` order after `addNote`, see the pitfall above): a clip with the notes (key 60, length 96,
  position 384), (key 64, length 8, position 0) and (key 67, length 192, position 192) maps to
  `64,8` then `67,192` then `60,96`; that clip as a whole comes out as **tonic 0 major `+0.828806133`**, runner-up
  **tonic 7 major `+0.644167473`** - each length stays attached to its own key.

### Step 2 - the weight of a pitch class is the sum of its note lengths in ticks
Ticks are passed through as they are: no conversion to seconds, bars or any tempo-dependent unit, so the song
tempo cannot change the answer (`TimePos::ticksPerBar()` is 192 by default but is never consulted here - changing
it with `TimePos::setTicksPerBar()` between two calls gives the same answer both times, because the tick counts are
what weigh). A pitch class carries **the sum** of the lengths of its notes: one note of 192 ticks weighs exactly as
sixteen notes of 12 ticks in the same pitch class (the longest note of a pitch class instead of the sum would answer
tonic 4 minor for that clip); multiplying every length in a clip by the same factor changes nothing. Measured with
the estimator on `main`:
- five notes of key 71 at length 48 plus an A-C-E triad at length 12: **tonic 11 minor `+0.670726390`**, runner-up
  **tonic 4 major `+0.636028688`**;
- the very same clip with the triad at length 240 instead: **tonic 9 minor `+0.787234447`**, runner-up
  **tonic 4 major `+0.711224834`**;
- counting notes instead of weighing them gives **tonic 4 major** for the first clip, which is wrong;
- the A triad with its A written as 16 notes of 12 ticks (positions 0, 12, ... 180, the 72 at 192 and the 76 at 384
  unchanged) answers exactly what the same clip with one 192-tick A answers: **tonic 9 minor `+0.888553105`**,
  runner-up **tonic 9 major `+0.777647146`**.

### Step 3 - a key number is a pitch class, whatever its range
The pitch class of a key number is that number modulo 12 into `0..11` - LMMS key 60 (C4, `Octave::Octave_4 +
Key::C`) is pitch class 0, the same C that `estimateKey` reports as tonic 0, and `src/gui/instrument/PianoView.cpp`
labels those keys "C". The adapter **never clamps or rejects a key number**: taking a key above 127 into the
`0..NumKeys - 1` range would change its pitch class - 127 is class 7 (`127 % 12 = 7`, a G) and 128 is class 8
(`128 % 12 = 8`, a G#) - and that range is only a sounding limit (see the base note and microtuner facts in
Context). A key number below 0 cannot reach a clip on this base (`setKey` clamps, `loadSettings` floors at 0), and
`estimateKey` wraps it anyway, so no special case is needed.

Measured with `estimateKey` on a four-note list - 69(192), 72(192), 76(192) and one note of length 400:
- the fourth note at key 128 (what LMMS's own constructor stores for a note built as key 130,
  `src/core/Note.cpp:45`): **tonic 9 major `+0.555797993`**, runner-up **tonic 1 major `+0.478117647`**;
- the same list with that one note clamped into `0..NumKeys - 1`, i.e. at key 127: **tonic 4 minor
  `+0.679701580`**, runner-up **tonic 0 major `+0.619614506`**.
A clamp therefore moves the answer from A major to E minor, because it moves 400 ticks of weight from pitch class 8
to pitch class 7.

### Step 4 - when there is no key at all
`detectClipKey(clip)` is exactly `estimateKey(keyedNotesForClip(clip))`: it never re-implements, re-scores or
second-guesses the estimator, and it never re-orders the notes. There is no answer - `std::nullopt`, not a
`KeyEstimate` with a default tonic, not an empty name - for:
- a null `clip`;
- a clip with no notes;
- a clip whose notes are all step notes (a beat clip);
- a clip whose counted notes all have length 0 or less;
- a clip whose histogram treats all 12 pitch classes alike, e.g. one note per key number 60..71 at the same length.
The rule is exactly equality, nothing more: those 12 notes plus one more C (key 72, so pitch class 0 carries twice
the weight of the others) do give an answer - **tonic 0 minor `+0.684191175`**, runner-up **tonic 0 major
`+0.598544911`**.
Measured for the normal case: the clip with notes 69(192), 72(192), 76(192) gives **tonic 9, `KeyMode::Minor`,
score `+0.888553105`**, runner-up **tonic 9, `KeyMode::Major`, `+0.777647146`**.

### Step 5 - the display name (`keyDisplayName`)
`<tonic name> <mode name>`: the name of `estimate.tonic` taken modulo 12 into `0..11`, then **exactly one space**,
then `major` for `KeyMode::Major` and `minor` for `KeyMode::Minor`. Nothing else - no octave number, no
translation (`QString::fromLatin1`), no leading or trailing space, no punctuation, and the mode word is not
capitalised. The twelve tonic names, in tonic order 0..11 (sharps for all five black-key tonics - this is the name
of a key, not the spelling of a note inside a bar, so pitch class 1 is always `C#` and never `Db`):

| tonic | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| name | C | C# | D | D# | E | F | F# | G | G# | A | A# | B |

Measured: `keyDisplayName` of the estimate of the clip 69(192), 72(192), 76(192) is exactly `A minor`, and of the
clip 60(192), 64(192), 67(192), 60(96), 67(96) exactly `C major`; tonic 6 with
`KeyMode::Minor` is `F# minor`, tonic 0 with `KeyMode::Major` is `C major`, tonic 3 with `KeyMode::Major` is
`D# major`, tonic 1 with `KeyMode::Minor` is `C# minor`. The wrap comes first, so a hand-built estimate of tonic 12
is `C major` and one of tonic -1 is `B minor`; the wrap is a real modulo 12 into `0..11`, not one octave of
correction, so a tonic more than an octave out is wrapped the same way: tonic 25 (`25 % 12 = 1`) with
`KeyMode::Major` is `C# major` and tonic -13 (`-13 % 12 = -1`, into class 11) with `KeyMode::Minor` is `B minor`.

### Step 6 - the clip is only read
None of the three functions changes anything about the clip: no `addNote`, `removeNote`, `clearNotes`, `setStep`,
`rearrangeAllNotes` or any other mutating call, no journal checkpoint, no change to a note's position, length, key,
type, volume, panning, detuning or selection, no change to the clip's name, length, type, mute or solo state, and no
change to the song. `Note::setSelected(bool)` is one of those mutating calls: after the call, a note that was
selected (`selected()` true) is still selected and one that was not is still not - the functions do not clear or set
a selection, in the clip they are given or anywhere else. Calling `detectClipKey` twice on the same clip gives the
same answer both times.

### Step 7 - nothing outside these files
In `include/DetectClipKey.h` and `src/core/DetectClipKey.cpp` - the two files the functions live in, and the only
two files this rule covers: no engine call (`Engine::` appears nowhere in them), no GUI header, no song or track
model, no CLI, and no printing (`qDebug`, `printf`, `puts`, `std::cout`, ...). `AGENTS.md` asks every public doc
comment for a usage example, so a comment in those files may name such a call - the rule is about the code, and a
comment is not a call. The test file of course does call `Engine::init(true)` / `Engine::destroy()` and include
`Engine.h`, `InstrumentTrack.h` and `Song.h`: that is how a `MidiClip` is built. The functions themselves do not
need an initialized engine to run.

### Your own test must have these four slots (exact names)
- `step_notes_never_count` - a beat clip gives no key, and step notes added to a melody clip do not change it.
- `the_weight_is_the_length_in_ticks` - the clips of step 2 above (the two triad lengths and the 16 notes of 12
  ticks).
- `keys_over_the_midi_range_are_not_clamped` - the fixture of step 3 above.
- `every_tonic_and_both_modes_have_a_name` - all 24 names of step 5.

## Acceptance criteria
- [ ] `keyedNotesForClip` maps a clip's notes to `"key,length"` pairs as in step 1, in `notes()` order: the clip
      with notes (60,96,384), (64,8,0), (67,192,192) gives `64,8`, `67,192`, `60,96`; a null clip gives an empty
      vector.
- [ ] Step notes are excluded: a clip of 8 step notes maps to nothing and gives no key; the melody 60(192),
      64(192), 67(192), 60(96), 67(96) gives **tonic 0 major `+0.738334300`** (runner-up tonic 4 minor
      `+0.677542026`), and stays exactly that answer after 20 step notes are added to it (they would make it
      tonic 9 minor).
- [ ] Length in ticks is the weight: tonic 11 minor `+0.670726390` for the five-48-tick-plus-12-tick-triad clip,
      tonic 9 minor `+0.787234447` for the same clip with a 240-tick triad; doubling every length of the A triad
      clip leaves score and answer unchanged; the A triad with one 192-tick A and the same clip with that A as 16
      notes of 12 ticks (18 notes in all) give the same answer, tonic 9 minor `+0.888553105`.
- [ ] Zero and negative lengths are passed through and change nothing: the mapping of the A triad clip plus notes
      76(-800) and 61(0) ends in `76,-800` and `61,0`, and the estimate is still tonic 9 minor `+0.888553105`; a
      clip of nothing but such notes gives no key.
- [ ] No clamping: a note built as key 130 (stored 128) at length 400 joins the A triad clip as `128,400` and
      makes it tonic 9 major `+0.555797993` - that clip with the key clamped to 127 instead answers tonic 4 minor
      `+0.679701580`, which is why a clamp is not allowed.
- [ ] Nothing else is filtered and nothing is changed on the way: an A triad whose 72 has `getVolume()` 0, whose 69
      is `setSelected(true)`, and whose 76 is panned to `PanningRight` and carries detuning info still maps to
      `69,192`, `72,192`, `76,192`, still answers tonic 9 minor `+0.888553105` (`A minor`), and still has exactly
      that one note selected - and the same volume, panning and detuning info - after the calls.
- [ ] `detectClipKey(clip)` equals `estimateKey(keyedNotesForClip(clip))` for the clips tested; no answer at all
      for a null clip, an empty clip, a beat clip, a clip of notes with no length and a 12-note equal-length
      chromatic clip.
- [ ] Clip and track mute/solo and the song tempo do not change the answer.
- [ ] `keyDisplayName` gives the exact names of step 5 for all 12 tonics in both modes, and `A minor` for the A
      triad clip; a hand-built tonic outside `0..11` is wrapped by a real modulo 12 - 12 → `C major`, -1 →
      `B minor`, 25 → `C# major`, -13 → `B minor`.
- [ ] The clip is untouched: note count, every note's position/length/key/type/volume/panning/detuning/selection,
      the clip's name, length, clip type, mute and solo are the same after the calls.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `DetectClipKeyTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no changes to `EstimateKey.h/.cpp`, `MidiClip`, `Note`, `Track`, `Song`,
  `InstrumentTrack`, `Microtuner`; no other new file.
- No GUI, no piano-roll marking, no action, no `lmms` CLI command, no `<aidata>` storage, no tooltip or label code.
- No song-level or multi-clip key, no combining of clips or tracks, nothing about pattern tracks or the
  `PatternClip` sub-track tree - a `MidiClip` only.
- No tempo/BPM detection, no keymap/scale/microtuner handling, no chord or progression analysis, no confidence
  threshold on the score (the runner-up and the score are reported by WP-1020 and are not filtered here).

## Git
- Branch `wp-1028-detectclipkey-key-midi-clip` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1028: detectClipKey - the musical key of a MIDI clip, named`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1028-detectclipkey-key-midi-clip.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1028-detectclipkey-key-midi-clip` off the integration base (`b891257bc`). Commit
`WP-1028: detectClipKey - the musical key of a MIDI clip, named`. Not pushed, not merged.

### Files (exactly the 5 + this task file)
`include/DetectClipKey.h`, `src/core/DetectClipKey.cpp`, `src/core/CMakeLists.txt` (one added line
`core/DetectClipKey.cpp`, between `core/DataFile.cpp` and `core/DrumSynth.cpp` - the sorted position),
`tests/src/core/DetectClipKeyTest.cpp`, `tests/CMakeLists.txt` (one added line
`src/core/DetectClipKeyTest.cpp`, between `src/core/ControlCatalogTest.cpp` and `src/core/EstimateKeyTest.cpp`).
Nothing else touched:

```
$ git show --stat --oneline HEAD
WP-1028: detectClipKey - the musical key of a MIDI clip, named
 TASKS/WP-1028-detectclipkey-key-midi-clip.md | 409 ++++++++++++++++++++
 include/DetectClipKey.h                      |  89 +++++
 src/core/CMakeLists.txt                      |   1 +
 src/core/DetectClipKey.cpp                   |  96 +++++
 tests/CMakeLists.txt                         |   1 +
 tests/src/core/DetectClipKeyTest.cpp         | 551 +++++++++++++++++++++++++++
 6 files changed, 1147 insertions(+)
```

### Build (never cmake/make/ctest by hand)
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1028-detectclipkey-key-midi-clip/build/lzb.3FMhvo
```
Warning-free and error-free in the tool's own build log:
```
$ grep -c "warning:" "$B/lz_build.log"
0
$ grep -c "error:" "$B/lz_build.log"
0
$ grep -E "tests passed|tests failed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 28
```
Rebuilds of the same tree reused the earlier dir with `--out "$B"`; the final state above is a fresh
`build/lzb.3FMhvo` from the canonical command.

### Unit tests
```
$ "$B/tests/DetectClipKeyTest"
********* Start testing of DetectClipKeyTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
QDEBUG : DetectClipKeyTest::initTestCase() Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.
PASS   : DetectClipKeyTest::initTestCase()
PASS   : DetectClipKeyTest::null_and_empty_clips_give_nothing()
PASS   : DetectClipKeyTest::notes_map_in_the_order_of_the_clip()
PASS   : DetectClipKeyTest::step_notes_never_count()
PASS   : DetectClipKeyTest::the_weight_is_the_length_in_ticks()
PASS   : DetectClipKeyTest::keys_over_the_midi_range_are_not_clamped()
PASS   : DetectClipKeyTest::zero_and_negative_lengths_are_handed_over()
PASS   : DetectClipKeyTest::nothing_else_is_filtered()
PASS   : DetectClipKeyTest::no_answer_when_there_is_nothing_to_correlate()
PASS   : DetectClipKeyTest::detect_clip_key_is_the_estimator_on_the_mapping()
PASS   : DetectClipKeyTest::mute_solo_and_tempo_do_not_change_the_answer()
PASS   : DetectClipKeyTest::every_tonic_and_both_modes_have_a_name()
PASS   : DetectClipKeyTest::the_clip_is_untouched()
PASS   : DetectClipKeyTest::cleanupTestCase()
Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 548ms
********* Finished testing of DetectClipKeyTest *********
```
The whole suite, `ctest` inside `lz_build.sh --test` and again by hand:
```
$ cd "$B/tests" && ctest --output-on-failure -j 8
100% tests passed, 0 tests failed out of 28
Total Test time (real) =  16.10 sec
```

### Acceptance criteria, and the slot that shows each
Every key answer below is asserted as one string `"tonic mode score, runner-up tonic mode score"` with the
scores printed to the 9 decimals the task file quotes them at (`QString::number(score, 'f', 9)`), so a wrong
answer or a wrong score names itself in the failure message.

- Mapping in `notes()` order, null clip (`notes_map_in_the_order_of_the_clip`, `null_and_empty_clips_give_nothing`):
  the clip with (60,96,384), (64,8,0), (67,192,192) maps to `64,8|67,192|60,96` - the `notes()` order, which
  `addNote()` sorts by `Note::lessThan`, not the order they were added in - and answers 0 major +0.828806133 /
  runner-up 7 major +0.644167473. `keyedNotesForClip(nullptr)` is empty and `detectClipKey(nullptr)` is
  `std::nullopt`, nothing dereferenced; an empty clip likewise.
- Step notes excluded (`step_notes_never_count`): 8 `addStepNote()` steps give a `BeatClip` with 8 notes in the
  clip, an empty mapping and `<no key>`. The melody 60(192), 64(192), 67(192), 60(96), 67(96) answers 0 major
  +0.738334300 / runner-up 4 minor +0.677542026; after 20 more `addStepNote()`s the clip holds 25 notes, the
  mapping is still the same 5 pairs, and the answer is still exactly that string (20 steps at key 69 would add
  240 ticks to pitch class 9 and make it A minor).
- Length in ticks is the weight (`the_weight_is_the_length_in_ticks`): five 71s at 48 plus a 12-tick A-C-E triad
  → 11 minor +0.670726390 / 4 major +0.636028688, and the test also asserts the answer does not start with
  `4 major` (that is what counting notes instead of weighing them gives); the same clip with a 240-tick triad
  → 9 minor +0.787234447 / 4 major +0.711224834; the triad with every length doubled (384 each) → the identical
  9 minor +0.888553105 / 9 major +0.777647146; one 192-tick A and the same clip with the A as 16 notes of 12
  ticks (18 notes, mapping asserted pair by pair) give the identical answer string.
- Zero and negative lengths pass through (`zero_and_negative_lengths_are_handed_over`): the A triad plus 76(-800)
  and 61(0) maps to `69,192|72,192|76,192|76,-800|61,0` and still answers 9 minor +0.888553105 / 9 major
  +0.777647146; a clip of only 76(-800), 61(0), 64(-1) maps all three and gives `<no key>`.
- No clamping (`keys_over_the_midi_range_are_not_clamped`): a note built as key 130 is stored by LMMS's own
  constructor as 128 (`QCOMPARE(high->key(), 128)`), joins the mapping as `128,400` and makes the clip answer
  9 major +0.555797993 / runner-up 1 major +0.478117647; the same clip with that note at 127 answers 4 minor
  +0.679701580 / 0 major +0.619614506 - the clamp moves 400 ticks from pitch class 8 to 7, which is why the
  adapter never clamps.
- Nothing else is filtered, nothing is changed on the way (`nothing_else_is_filtered`): an A triad whose 72 has
  `setVolume(0)`, whose 69 is `setSelected(true)` and whose 76 is `setPanning(PanningRight)` and carries detuning
  (`createDetuning()` plus two `putValue()` nodes, `hasDetuningInfo()` verified true) maps to
  `69,192|72,192|76,192`, answers 9 minor +0.888553105 / 9 major +0.777647146 and names `A minor`; after the calls
  exactly that one note is still selected, the silent note's volume, the panning and the detuning info are
  unchanged, and the whole clip snapshot taken before the calls compares equal to the one after.
- `detectClipKey(clip) == estimateKey(keyedNotesForClip(clip))` (`detect_clip_key_is_the_estimator_on_the_mapping`):
  asserted as equal answer strings for a melody triad clip, the 5-note C melody, a beat clip and a clip mixing a
  negative-length note, an ordinary note and a step note - the last two of those have no answer at all, so the
  equality also covers `std::nullopt` on both sides. No answer: null clip, empty clip, beat clip, all-notes-without-
  length clip (`zero_and_negative_lengths_are_handed_over`), and one note per key 60..71 at equal length
  (`no_answer_when_there_is_nothing_to_correlate`), while the same chromatic plus one more C does answer
  0 minor +0.684191175 / 0 major +0.598544911.
- Mute, solo and tempo (`mute_solo_and_tempo_do_not_change_the_answer`): the A triad answer is unchanged with the
  clip muted and soloed and its track muted and soloed, with the song tempo moved 140 → 80 → 140, and with
  `TimePos::setTicksPerBar(96)` between calls and restored - the weights are tick counts, so neither a tempo nor a
  ticks-per-bar change reaches the answer.
- Names (`every_tonic_and_both_modes_have_a_name`): all 24 hand-built estimates give exactly
  `C C# D D# E F F# G G# A A# B` + ` major`/` minor`; the wraps 12 → `C major`, -1 → `B minor`, 25 → `C# major`,
  -13 → `B minor`; and the real clips give `A minor` (the A triad) and `C major` (the 5-note C melody).
- The clip is untouched (`the_clip_is_untouched`): a clip with a selected note, a negative-length note panned left
  at volume 20 with detuning, a step note, a set name and the clip muted is snapshotted line by line - clip name,
  length, type, mute, solo and every note's position, length, key, type, volume, panning, selection and detuning -
  then all three functions are called, `detectClipKey` twice, and the snapshot compares equal, the note count and
  the mapping are unchanged, the clip type is still `MelodyClip` and the song tempo is unchanged.
- Warning-free build, all tests green: `grep -c warning:` and `grep -c error:` on the tool's build log both 0,
  `ctest` 28/28 including `DetectClipKeyTest`.
- Nothing outside the two implementation files (step 7):
  ```
  $ grep -nE "Engine::|qDebug|printf|std::cout|puts\(|#include <Q|Song\.h|InstrumentTrack\.h" \
        include/DetectClipKey.h src/core/DetectClipKey.cpp
  include/DetectClipKey.h:32:#include <QString>
  ```
  The single hit is the `QString` include the interface requires; there is no engine call, no GUI header, no
  track/song model and no printing in either file. The test file does call `Engine::init(true)` /
  `Engine::destroy()` and includes `Engine.h`, `InstrumentTrack.h` and `Song.h`, as the task file says it must to
  build a `MidiClip`.

### Two things a reviewer should know
- Every score quoted by the task file was reproduced exactly, with no fudge: before writing the test I
  re-implemented WP-1020's histogram + Pearson correlation independently in Python (`python3 -I`, throwaway script
  outside the repo) over the fixtures as the task file describes them, and all 13 fixtures came out with the quoted
  tonic, mode, score and runner-up to the 9th decimal. The QtTest assertions then passed on the first run, so the
  task file's numbers, WP-1020's behaviour and this adapter agree.
- The fixtures use the `InstrumentTrack track(song); MidiClip clip(&track);` pattern from
  `tests/src/tracks/AutomationTrackTest.cpp` (both on the stack, so the clip unregisters with its track), and every
  `MidiClip::addNote()` call passes `false` as its second argument - its default `true` dereferences
  `gui::getGUI()->pianoRoll()` and would crash GUIless. `addStepNote()` is used for step notes, so the excluded
  notes are exactly what LMMS itself builds for a beat clip.
