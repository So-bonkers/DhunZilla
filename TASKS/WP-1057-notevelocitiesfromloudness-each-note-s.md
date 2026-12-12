---
id: WP-1057
title: noteVelocitiesFromLoudness() - every note's own loudness inside a stereo buffer as its MIDI velocity
phase: C
status: ready
depends_on: []
estimate_agent_hours: 3
human_review: none
touches: [include/NoteVelocitiesFromLoudness.h, src/core/NoteVelocitiesFromLoudness.cpp, src/core/CMakeLists.txt, tests/src/core/NoteVelocitiesFromLoudnessTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

`dz/docs/PLAN.md` row "Sing/hum → instrument (T1)" lists **"Velocity from loudness (1057)"** as queued: the pitch-track
chain (1039 → 1040) already turns a sung line into `MidiFileNote`s, but every one of them gets the same kind of
velocity, taken from pitch confidence - not from how loud that part of the recording actually was. This WP is the pure
function that fixes that, ahead of any menu action: **a stereo buffer and a list of notes in, one velocity per note
out**. Nothing here is wired into a song, a clip, an instrument or the GUI.

Measured on the base commit (`31ade442c90b`), verify it yourself:

- **Nothing turns an audio level into a velocity.** `git grep -l -i velocity HEAD -- src/core include` lists 22 files,
  all MIDI/note plumbing: `Midi.h` (`MidiMaxVelocity = 127`), `MidiEvent.h::velocity()`, `MidiPort.h` /
  `NotePlayHandle.cpp` (base velocity), `InstrumentMidiIOView.h` spin boxes, `NoteImport.cpp` (validates a note's
  `velocity` as a finite number in `0 .. 1` and maps it with `velocity * 100.0` to a `volume_t`). No function reads a
  sample and produces a velocity.
- **The velocity scale to match**: `include/MidiFileReader.h:43` - `double velocity = 0.0; // the MIDI velocity byte /
  127, so 1/127 .. 1`. So answers here are plain doubles in `0.1 .. 1.0` on that same scale; nothing writes a MIDI byte.
- **The notes come from WP-1040**: `include/NotesFromPitchTrack.h` -
  `notesFromPitchTrack(const PitchTrack& track, double centsJump, double maxGapSeconds, double minNoteSeconds)` returns
  `std::vector<MidiFileNote>` with `start`/`length` in **seconds**. `MidiFileNote`
  (`include/MidiFileReader.h:38-47`) is `{double start; double length; int key; double velocity; int channel;}`.
  Do not change that file, and do not change the notes - the velocities come back as a separate list.
- **Loudness already in the tree is the wrong tool**: `include/Loudness1770.h` measures gated integrated LUFS for a
  whole buffer (K-weighted, block-gated, ITU-R BS.1770-4), and `include/AudioAnalysis.h`'s `analyzeSamples()` reports
  `peak`/`rms`/`dcOffset`/clipping/silence **per channel** of a whole buffer - a per-channel RMS is not the mono mix
  asked for here (the anti-phase case below shows the difference: the mix of 0.5 and -0.5 is silence). Per-note
  loudness here is plain unweighted RMS of the mono mix of the note's own frames. Do not reuse or modify either file;
  the acceptance check keeps both untouched.
- **The refusal pattern to copy**: `include/EstimateKeyFromAudio.h` / `include/ReduceNoise.h` style -
  `std::optional<...>`, `std::nullopt` for an impossible measurement, `const SampleFrame* buffer, f_cnt_t frames,
  int sampleRate` as the first three parameters.
- **`f_cnt_t` is unsigned 64 bit** (`include/LmmsTypes.h:43`), so a frame index computed from a `double` product has to
  live in a signed type (`std::int64_t`) before it is compared with a note that starts before the buffer.
- `SampleFrame` (`include/SampleFrame.h`) gives `left()`, `right()` and `operator[](size_t)`; `LMMS_EXPORT` comes from
  `lmms_export.h`.

Numbers below were measured with the reference implementation on this base commit and are what the hidden check
compares against. Make your code agree with them; do not restate them as something to hope for.

## Spec - normative

New files, plus one line added to each of two CMakeLists files. Nothing else changes.

- `include/NoteVelocitiesFromLoudness.h`
- `src/core/NoteVelocitiesFromLoudness.cpp`
- `tests/src/core/NoteVelocitiesFromLoudnessTest.cpp`
- `src/core/CMakeLists.txt`: add a line that is exactly a tab followed by `core/NoteVelocitiesFromLoudness.cpp`, and
  `tests/CMakeLists.txt`: a line that is exactly a tab followed by
  `src/core/NoteVelocitiesFromLoudnessTest.cpp`. Both inside their existing list (`set(LMMS_SRCS ...)` /
  `set(LMMS_TESTS ...)`), each exactly once, with items before and after it.
  **How the check decides "sorted position"**, exactly: it looks at the nearest lines above and below that match
  `^\t[A-Za-z0-9_/.+-]+\.cpp$` and requires `prev <= yours <= next` compared with **`line.strip().lower()` - the
  comparison is case-insensitive because the check lowercases both sides**. That ordering puts your line *after*
  `core/NotesFromPitchTrack.cpp` and *before* `core/Oscillator.cpp` (at base `31ade442c90b`), and the test line *after*
  `src/core/NotesFromPitchTrackTest.cpp` and *before* `src/core/ProjectDiffTest.cpp`. Sorting case-sensitively instead -
  plain ASCII, where `NoteV` sorts before `Notes` - puts the line between `core/NotePlayHandle.cpp` and
  `core/NotesFromPitchTrack.cpp`, and that FAILS the check even though everything else is right. If your base has
  gained other list items, the rule above still decides; only the named neighbours move.

The header, in `namespace lmms`, with include guard `LMMS_NOTE_VELOCITIES_FROM_LOUDNESS_H`, declares exactly this
function (the check compares the declaration with all whitespace collapsed, so any legal line wrap passes; the tokens,
the default argument and the trailing return type must be exactly these):

```cpp
LMMS_EXPORT auto noteVelocitiesFromLoudness(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, const std::vector<MidiFileNote>& notes, double floorDbfs = -48.0)
	-> std::optional<std::vector<double>>;
```

**The header has to compile on its own** - include everything that declaration needs, in the header itself:
`SampleFrame.h`, `LmmsTypes.h` (for `f_cnt_t`), `MidiFileReader.h` (for `MidiFileNote`, by value inside the vector, so a
forward declaration is not enough), `<optional>`, `<vector>` and `lmms_export.h` (for `LMMS_EXPORT`). Do not count on
includes in the `.cpp` or in a test: the acceptance check compiles its own probe translation unit that includes only
`NoteVelocitiesFromLoudness.h` and `SampleFrame.h`, and it builds your test file, which includes your header alone.

The rules, in this order:

1. **Refusals** return `std::nullopt`: `buffer == nullptr`; `sampleRate <= 0`; `floorDbfs` not finite, or `>= 0.0`; and
   any sample among the `frames` frames whose `left()` or `right()` is not finite - the whole buffer has to be sound
   before any note is measured, so a NaN outside every note's range still refuses. A non-finite sample at index
   `>= frames` is not part of the buffer and does not refuse. Which refusal fires first is not observable; a refused
   call changes nothing. `frames == 0`, an empty `notes`, and notes nothing can be measured are **not** refusals.
2. **The frames a note covers** are the half-open range `[firstFrame, endFrame)` - start inclusive, end exclusive - with
   ```
   firstFrame = llround(clamp(note.start * sampleRate,                 0.0, double(frames)))
   endFrame   = llround(clamp((note.start + note.length) * sampleRate, 0.0, double(frames)))
   ```
   both products taken in `double`. The clamp happens **before** the rounding to the nearest whole frame (halves away
   from zero), which is what keeps a note partly or wholly outside the buffer, and one whose product overflowed to
   infinity, away from undefined behaviour. Convert seconds to frames with `std::llround` (the check greps for
   `llround` in the `.cpp`); a truncating or ceiling conversion fails. A note is measured over its own frames whatever
   its length: a chord note of three seconds (`[2 * sampleRate, 5 * sampleRate)` of the demo - 132300 frames at
   44100 Hz) and a note over the whole song (`[0, frames)` - 5594368 frames for that demo) go through exactly this
   rule; nothing special-cases a long note, one that starts at frame 0 or one that ends at the last frame.
3. **The loudness of that range is the mono mix**: every frame contributes `mono = (double(left()) + double(right())) / 2.0`
   as a `double`; `rms` is the square root of the mean of the squares of those (summed in `double`); and
   `dbfs = 20 * log10(rms)` (the check greps for `log10`). It is *not* the mean of the two channels' powers, not the
   louder channel, and not `(abs(left) + abs(right)) / 2`.
4. **The velocity** is `0.1 + 0.9 * (dbfs - floorDbfs) / (0.0 - floorDbfs)`, clamped to `[0.1, 1.0]`: `floorDbfs` dBFS
   or quieter answers `0.1`, 0 dBFS answers `1.0`, and anything louder than 0 dBFS stays at `1.0`.
5. **A note nothing can be measured answers exactly `0.1`**, without reading anything: an empty frame range
   (`endFrame <= firstFrame`, which covers `length` 0, a negative length, a note wholly outside the buffer and a range
   shorter than half a frame), a `start` or `length` that is not finite, and a range of digital silence (`rms == 0`).
6. **One value per note, in the order `notes` holds them** - never sorted, never merged; duplicates and overlaps are
   measured separately. `notes` is never changed, its own `velocity` included, and `buffer` is only read. The returned
   vector belongs to the caller: it must not be a shared or static object.
7. **Deterministic**: the same arguments answer bit-identically, before and after a refused call.
8. **Pure core code.** The check blanks comments and then searches the code of BOTH new files -
   `src/core/NoteVelocitiesFromLoudness.cpp` and `include/NoteVelocitiesFromLoudness.h` - and fails on any of these,
   so none of them may appear (not in your test file, which it does not scan, and not in the two files' comments, which
   it ignores):
   - an include of `Engine.h`, `AudioEngine.h`, `Song.h`, `Track.h`, `Clip.h`, `Mixer.h`, `Plugin.h`, `Instrument.h` or
     `ProjectJournal.h`;
   - `Engine::`, `AudioEngine::` or `ProjectJournal::`;
   - an include whose path contains `QApplication`, `QWidget`, `QPushButton`, `QPainter` or `widgets/`;
   - the words `qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`;
   - the words `std::cout`, `std::cerr`, `std::clog`, `cout`, `cerr`, `clog`, `printf`, `fprintf`, `sprintf`, `puts`,
     `fputs`, `stdout` or `stderr` - whole words, so they also count inside a string literal (a name like
     `stdoutBuffer` is not a whole word and does not).
   In addition the check greps `/home/` in `src/core/NoteVelocitiesFromLoudness.cpp`: no absolute path there.

`sampleRate` only turns seconds into frames: the same frames asked for at 44100 Hz and at 88200 Hz answer identically.

**Measured on the reference - your answers must reproduce these.** A 440 Hz sine whose RMS is `-6 dBFS` (44 whole
cycles in each 0.1 s window, so the RMS is exact) answers **0.887500000** for every note at the default floor, and
`-24 dBFS` answers **0.550000000** - both inside 1e-6. Constant-level stereo buffers (both channels equal, a level
exactly representable as a `float`): 1.0 → **1.000000000**, 0.5 (= -6.0206 dBFS) → **0.887113752**, 0.25 →
**0.774227503**, 0.0625 (= -24.0824 dBFS) → **0.548455007**, and 2.0 (+6.02 dBFS, above 0 dBFS) → **1.000000000**.
Channel handling, over the same frames: 0.5 in both channels → **0.887113752**, 0.5 in one channel only →
**0.774227503** (6.02 dB down), 0.5/-0.5 (anti-phase) → **0.100000000** (the mix is silence), 0.5/0.125 →
**0.810568758** = what a 0.3125 mono mix gives, 0.5/-0.25 → **0.661341255** = what a 0.125 mono mix gives, and the
two channels swapped answer bit-identically. The `floorDbfs` parameter moves the whole range: a -6 dBFS tone gives
**0.1** at floor -0.5 and at -6.0, **0.55** at -12, **0.775** at -24, **0.94375** at -96, **0.9625** at -144 and
**0.9946** at -1000. Exactly at the floor the answer is 0.1 to within the last bits of the double arithmetic (the
reference measured 0.1 + 2.4e-17 there, because the caller's `20 * log10(level)` and the library's are not always the
same double) - a level a 6 dB step below the floor answers 0.1 and one step above answers well clear of it (0.325 for
0.125 with the floor at 0.0625's level). On real music - the bundled `data/projects/demos/Ashore.mmpz` rendered to
WAV by this reference (44100 Hz, 5594368 frames, 126.9 s), one note per second: the first second answers **0.100000**
(its intro is silent), then **0.283460**, **0.248391**, **0.158081**, **0.399468**, **0.413218**, **0.390561**; the
three-second chord note `[2 s, 5 s)` answers **0.325395**; the note over the whole song `[0, 5594368)` answers
**0.709294**; and across the whole song the loudest second answers **0.8382** against the quietest **0.1000**.

**Your own test** `tests/src/core/NoteVelocitiesFromLoudnessTest.cpp` is a `QTEST_GUILESS_MAIN` QtTest with these six
cases, named exactly (the check greps each `void <name>`):

- `refusesWhatItCannotMeasure`
- `theStatedTonesLandOnTheStatedVelocities`
- `silenceAndNotesWithoutFramesAnswerTheFloorVelocity`
- `theFrameRangeIsEndExclusiveAndRoundsToWholeFrames`
- `theLoudnessIsTheMonoMixOfTheTwoChannels`
- `theAnswerFollowsNoteOrderAndNothingIsChanged`

Keep the fixtures exact: a level the test compares to better than 1e-9 has to be a `float`-exact level (0.5, 0.25,
0.125, 0.0625, 0.03125, 0.3125) or the expected value has to be computed from the `float`s actually stored - a value
like 0.05 is not a `float` and drifts the answer by ~1e-8. Note that Qt's `QCOMPARE` compares doubles fuzzily, so a
promise of bit-exactness needs `QVERIFY(a == b)`.

## Acceptance criteria

- [x] Rule 1: `nullptr` at any `frames`, `sampleRate` 0 and -44100, `floorDbfs` of 0.0, 0.0001, 12.0, NaN, +Inf, -Inf
      all return `nullopt`; `sampleRate` 1 and 192000 are accepted; `floorDbfs` -0.0001 and -1e9 are accepted; a NaN or
      ±Inf sample in either channel refuses whether it sits at frame 0, at the last frame of a note's range, one frame
      past it, in the middle or at the last frame of the buffer - also with an explicit floor, with no notes at all and
      with a note range that never reaches it; the same sample at index `>= frames` does not refuse and does not change
      the answer; `notes` empty answers an empty vector and `frames` 0 answers `0.1` per note, both accepted.
- [x] The default floor is -48.0: a call without the argument answers bit-identically to one with `-48.0` and
      differently from one with any other floor.
- [x] Rule 2: a note that ends exactly at a level step does not take that frame, and one that starts there does not
      take the frame before it; a note partly outside the buffer is measured over the part inside; one wholly past the
      end of a shorter buffer answers `0.1`; `[-30, 100)` is measured over `[0, 100)`; offsets of a quarter and three
      quarters of a frame round to the nearest whole frame (measured: ranges `[22000, 44000)`, `[22001, 44001)`,
      `[21999, 43999)` over the same buffer answer **0.548455007**, **0.548510508**, **0.548687860** - a truncating
      conversion cannot tell those apart).
- [x] Rules 3-5 and the numbers above, including the anti-phase, lone-channel, swapped-channel and unequal-channel
      cases, the `floorDbfs` sweep, and `0.1` exactly for silence, for a `length` of 0 or less, for a range shorter
      than half a frame, for notes wholly outside the buffer and for `start`/`length` NaN, ±Inf and absurd finite
      values (`1e300`, `1e308`, `-1e300`) without a crash.
- [x] Rules 6-7: ten notes in mixed order answer in note order against an independent implementation of the rules over
      explicitly chosen frame ranges (to 1e-9), duplicates and overlapping notes are measured separately, `notes` keeps
      `start`, `length`, `key`, `velocity` and `channel` unchanged, the buffer keeps every sample, the answer of the
      same call twice is bit-identical (also across a refused call in between), writing over a returned vector does not
      affect the next call, and 44100 / 48000 / 8000 / 88200 Hz behave as rules 2 and 8 say.
- [x] Real music - **verified by the hidden acceptance check, not required in your own test.** The check renders the
      bundled `data/projects/demos/Ashore.mmpz` itself and hands the WAV to its own probe through the environment
      variable it sets for it; your test never renders anything and needs no fixture file. What that probe does: over
      the rendered demo it takes one note per second, a mid-song chord note `[2 s, 5 s)` and a whole-song note
      `[0, frames)`, and compares every answer with an independent implementation of rules 2-4 to 1e-9 over the frame
      ranges the probe chose; all answers must lie in `[0.1, 1.0]`, and the loudest and the quietest second must differ
      by more than 0.05. The reference measures 0.100000, 0.283460, 0.248391, 0.158081, 0.399468, 0.413218, 0.390561
      for the first seconds, 0.325395 for the chord `[2 s, 5 s)`, 0.709294 for the whole-song note `[0, 5594368)`, and
      loudest second 0.8382 against quietest 0.1000. You may
      reproduce that by hand (`QT_QPA_PLATFORM=offscreen lmms render data/projects/demos/Ashore.mmpz -f wav -o
      /tmp/ashore.wav` and a short program of your own), but nothing in your test depends on it.
- [x] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `NoteVelocitiesFromLoudnessTest`.

## Out of scope - do NOT touch

- No GUI, no menu action, no clip or piano-roll change, no `src/gui/**`, no `data/**`.
- Do not change `include/MidiFileReader.h`, `src/core/MidiFileReader.cpp`, `include/NotesFromPitchTrack.h`,
  `src/core/NotesFromPitchTrack.cpp`, `include/SampleFrame.h`, `include/LmmsTypes.h`, `include/Loudness1770.h`,
  `src/CMakeLists.txt`, `cmake/**` or any submodule.
- No BS.1770 / K-weighted loudness, no peak or true-peak level, no normalisation, no limiter, no compression curve, no
  per-note gain applied to audio - this function returns numbers, it never writes samples.
- No MIDI writing, no velocity quantisation to MIDI bytes, no resampling, no note detection or onset detection: the
  notes are given.
- No new dependency, no new CMake target, no config or preset file.
- Nothing in this WP reads a file, an environment variable or global state: every input arrives as an argument, and the
  only thing that outlives the call is the vector that is returned. That sentence describes the reference; the check
  greps none of it (rule 8's list is the enforced part, and the observable half - the returned vector being the
  caller's own copy - has its own probe).

## Git

- Branch `wp-1057-note-velocities-from-loudness` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1057: noteVelocitiesFromLoudness() - each
  note's own loudness in a stereo buffer as its MIDI velocity`. Stage explicit paths only (never `git add -A`): the
  three new files, the two CMakeLists, and `TASKS/WP-1057-notevelocitiesfromloudness-each-note-s.md` with the handoff
  filled in. That task file is not out of scope: the acceptance check's scope probe always allows this WP's own
  `TASKS/WP-1057-*.md` besides the five files above.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What changed

- `include/NoteVelocitiesFromLoudness.h` - new. `namespace lmms`, guard
  `LMMS_NOTE_VELOCITIES_FROM_LOUDNESS_H`, the one declaration exactly as specified, and the includes it needs on its own:
  `<optional>`, `<vector>`, `LmmsTypes.h`, `MidiFileReader.h`, `SampleFrame.h`, `lmms_export.h`.
- `src/core/NoteVelocitiesFromLoudness.cpp` - new. Rules 1-7 in that order: refusals; the whole-buffer finiteness scan;
  per-note `frameAt()` (product in double, `std::clamp` into the buffer, then `std::llround`, result in
  `std::int64_t`); `monoMixRms()` over `[firstFrame, endFrame)` as `(left + right) / 2` summed in double;
  `velocityFor()` with `20.0 * std::log10(rms)` mapped from `floorDbfs` onto `0.1 .. 1.0` and clamped.
- `tests/src/core/NoteVelocitiesFromLoudnessTest.cpp` - new, `QTEST_GUILESS_MAIN`, the six named cases.
- `src/core/CMakeLists.txt` and `tests/CMakeLists.txt` - one tab-first line each, in the sorted position the check
  decides (case-insensitive), verified:

```
$ grep -n -B1 -A1 "NoteVelocitiesFromLoudness" src/core/CMakeLists.txt tests/CMakeLists.txt | cat -A | grep -v '^--'
66-^Icore/NotesFromPitchTrack.cpp$
67:^Icore/NoteVelocitiesFromLoudness.cpp$
68-^Icore/Oscillator.cpp$
31-^Isrc/core/NotesFromPitchTrackTest.cpp$
32:^Isrc/core/NoteVelocitiesFromLoudnessTest.cpp$
33-^Isrc/core/ProjectDiffTest.cpp$

$ git status --short
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1057-notevelocitiesfromloudness-each-note-s.md
?? include/NoteVelocitiesFromLoudness.h
?? src/core/NoteVelocitiesFromLoudness.cpp
?? tests/src/core/NoteVelocitiesFromLoudnessTest.cpp
```

Nothing else in the tree changed; `build/` is gitignored. No file outside the five above was touched -
`MidiFileReader.*`, `NotesFromPitchTrack.*`, `SampleFrame.h`, `LmmsTypes.h`, `Loudness1770.h`, `AudioAnalysis.h`,
`src/CMakeLists.txt`, `cmake/**` and the submodules are untouched (`git status` above).

### Rule 8's scans over the two new source files

```
$ grep -nEw 'cout|cerr|clog|printf|fprintf|sprintf|puts|fputs|stdout|stderr|qDebug|qInfo|qWarning|qCritical|qFatal|qCDebug|qCInfo|qCWarning|qCCritical' \
      include/NoteVelocitiesFromLoudness.h src/core/NoteVelocitiesFromLoudness.cpp
$ grep -nE 'Engine::|AudioEngine::|ProjectJournal::|QApplication|QWidget|QPushButton|QPainter|widgets/|Engine\.h|AudioEngine\.h|Song\.h|Track\.h|Clip\.h|Mixer\.h|Plugin\.h|Instrument\.h|ProjectJournal\.h' \
      include/NoteVelocitiesFromLoudness.h src/core/NoteVelocitiesFromLoudness.cpp
$ grep -n '/home/' src/core/NoteVelocitiesFromLoudness.cpp include/NoteVelocitiesFromLoudness.h
$ echo no matches above; grep -c "llround\|log10" src/core/NoteVelocitiesFromLoudness.cpp
3
```

### Build and unit tests

```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test
<workspace>/par/WP-1057-notevelocitiesfromloudness-each-note-s/build/lzb.SPmHiP        # printed dir, exit status 0
$ grep -ci warning "$B/lz_build.log"; grep -ci error "$B/lz_build.log"
0
0

$ for t in "$B"/tests/*Test; do timeout 300 "$t" > /dev/null 2>&1 || echo "FAILED: $t"; done
test binaries: 49  passing: 49  failing: 0

$ "$B/tests/NoteVelocitiesFromLoudnessTest"
********* Start testing of NoteVelocitiesFromLoudnessTest *********
PASS   : NoteVelocitiesFromLoudnessTest::initTestCase()
PASS   : NoteVelocitiesFromLoudnessTest::refusesWhatItCannotMeasure()
PASS   : NoteVelocitiesFromLoudnessTest::theStatedTonesLandOnTheStatedVelocities()
PASS   : NoteVelocitiesFromLoudnessTest::silenceAndNotesWithoutFramesAnswerTheFloorVelocity()
PASS   : NoteVelocitiesFromLoudnessTest::theFrameRangeIsEndExclusiveAndRoundsToWholeFrames()
PASS   : NoteVelocitiesFromLoudnessTest::theLoudnessIsTheMonoMixOfTheTwoChannels()
PASS   : NoteVelocitiesFromLoudnessTest::theAnswerFollowsNoteOrderAndNothingIsChanged()
PASS   : NoteVelocitiesFromLoudnessTest::cleanupTestCase()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 2ms
```

The reference numbers are reproduced inside 1e-9 by `theStatedTonesLandOnTheStatedVelocities` and
`theLoudnessIsTheMonoMixOfTheTwoChannels`: 0.887500000 and 0.550000000 for the -6 and -24 dBFS tones, 1.000000000 /
0.887113752 / 0.774227503 / 0.548455007 / 1.000000000 for the constant levels 1.0, 0.5, 0.25, 0.0625 and 2.0, the
floor sweep 0.1 / 0.1 / 0.55 / 0.775 / 0.94375 / 0.9625 / 0.9946 at floors -0.5, -6, -12, -24, -96, -144 and -1000,
and 0.887113752 / 0.774227503 / 0.100000000 / 0.810568758 / 0.661341255 for 0.5-0.5, 0.5-0, 0.5-(-0.5), 0.5-0.125 and
0.5-(-0.25). Fixture detail worth passing on: a 440 Hz sine at 44100 Hz has a 100.227-frame cycle, so a note window
only measures the exact tone rms when its length is a whole number of cycles - multiples of 2205 frames (22 cycles).
Bit-identity is asserted with `QVERIFY(a == b)` (the default-floor check, the swapped-channel check, the twice-called
and refused-call checks, and the empty-buffer answers' exact 0.1); values measured over a range are compared to an
independent implementation of rules 2-4 to 1e-9.

### The header on its own

`header_probe.cpp` (kept outside the repo, under `<tmp>/wp1057_probe/`) is a translation unit that includes only
`NoteVelocitiesFromLoudness.h` and `SampleFrame.h`, takes the function's address with the exact signature and calls it
without the floor argument:

```
$ c++ -std=c++20 -Wall -Wextra header_probe.cpp "$B/src/CMakeFiles/lmmsobjs.dir/core/NoteVelocitiesFromLoudness.cpp.o" \
      -I include -I "$B/src" -I "$B" -isystem .../qt5 -isystem .../qt5/QtCore -lQt5Core -o header_probe
$ ./header_probe
COMPILED from a TU that includes only NoteVelocitiesFromLoudness.h + SampleFrame.h
default floor is -48.0: yes, answer 0.887113752        # bit-identical to the call with -48.0, exit 0
```

### Real music (the hidden check's own probe; reproduced by hand here)

`QT_QPA_PLATFORM=offscreen "$B/lmms" render data/projects/demos/Ashore.mmpz -f wav -o <tmp>/wp1057_probe/ashore.wav`
gave 5594368 frames at 44100 Hz. `probe.cpp` (outside the repo) hands that WAV to
`lmms::noteVelocitiesFromLoudness()` and compares every answer with an independent implementation of rules 2-4:

```
buffer: 5594368 frames at 44100 Hz
note  0 [   0.000 s,   1.000 s] -> 0.100000000   independent 0.100000000
note  1 [   1.000 s,   1.000 s] -> 0.283459793   independent 0.283459793
note  2 [   2.000 s,   1.000 s] -> 0.248391080   independent 0.248391080
note  3 [   3.000 s,   1.000 s] -> 0.158081295   independent 0.158081295
note  4 [   4.000 s,   1.000 s] -> 0.399467964   independent 0.399467964
note  5 [   5.000 s,   1.000 s] -> 0.413218077   independent 0.413218077
note  6 [   6.000 s,   1.000 s] -> 0.390561292   independent 0.390561292
note  7 [   7.000 s,   1.000 s] -> 0.522973430   independent 0.522973430
note  8 [   8.000 s,   1.000 s] -> 0.566518339   independent 0.566518339
note  9 [   9.000 s,   1.000 s] -> 0.560262922   independent 0.560262922
note 10 [  10.000 s,   1.000 s] -> 0.561721022   independent 0.561721022
note 11 [  11.000 s,   1.000 s] -> 0.596368439   independent 0.596368439
note 12 [   2.000 s,   3.000 s] -> 0.325395398   independent 0.325395398
note 13 [   0.000 s, 126.856 s] -> 0.709293694   independent 0.709293694
loudest second 0.8382, quietest second 0.1000, max disagreement with the rule 5.55e-17
```

Every one of those matches the numbers in the spec: 0.100000, 0.283460, 0.248391, 0.158081, 0.399468, 0.413218,
0.390561 for the first seconds, 0.325395 for the chord, 0.709294 for the whole-song note, loudest 0.8382 against
quietest 0.1000 (a difference of 0.7382, well over 0.05), and all answers lie in `0.1 .. 1.0`. The probe exits 0 only
if the disagreement with its own implementation of rules 2-4 stays under 1e-9.

One number in the spec I could not reproduce, and it is not a disagreement about the rule: the measured offsets
"ranges `[22000, 44000)`, `[22001, 44001)`, `[21999, 43999)` over the same buffer answer 0.548455007, 0.548510508,
0.548687860" belong to a fixture buffer the task does not give. Over the rendered demo those same three frame ranges
answer 0.143392260, 0.143393570 and 0.143390819 - different values, same one-frame sensitivity, which is what the
sentence is testing. Round-to-nearest rather than truncation is pinned down in
`theFrameRangeIsEndExclusiveAndRoundsToWholeFrames` on a fixture built for it: a buffer of 0.0625 with 0.5 in
`[22000, 44000)` answers the 0.5 value for start offsets 0 and 0.25 frames and a measurably quieter answer for an
offset of 0.75 frames (`[22001, 44001)`, which gains frame 44000 at 0.0625), so a truncating conversion cannot pass.

### PROPOSE

- `dz/docs/PLAN.md` row "Sing/hum -> instrument (T1)" still lists "Velocity from loudness (1057)" as queued; now that
  the function exists it should move to done. Out of this WP's scope, so it was not touched.
- Nothing else outside the five files needed to change.
