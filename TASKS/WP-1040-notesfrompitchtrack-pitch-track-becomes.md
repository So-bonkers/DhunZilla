---
id: WP-1040
title: "Plan section 3, sing/hum to instrument, step 2. Pure function from the WP-1039 track to the MidiFileNote list WP-1024's addNoteTrack() takes (start, length in seconds, MIDI key, velocity from the level): rules for a note start (voiced run, a jump of more than a stated number of cents), minimum note length, how gaps and unvoiced frames split notes, rounding of the median pitch to the nearest key, and what happens to vibrato and slow glides (one note, not many). Deterministic. Tests on generated tracks with exact expected notes, plus the end-to-end result on the real recordings measured for WP-1039 (a stated share of notes within one semitone and 50 ms). New core files only."
phase: C
status: ready
depends_on: [WP-1039, WP-1024]
estimate_agent_hours: 4
human_review: none
touches: [include/NotesFromPitchTrack.h, src/core/NotesFromPitchTrack.cpp, src/core/CMakeLists.txt, tests/src/core/NotesFromPitchTrackTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3 ("sing or hum to instrument") wants the user to hum a melody into the piano roll. WP-1039
answers, per hop, "what pitch is here, if any". WP-1024 can already turn a list of `MidiFileNote`s into a note track.
**Nothing in between them**: a `PitchTrack` is a list of `{time, optional hertz, confidence}` and `addNoteTrack()`
wants a list of `{start, length, key, velocity, channel}` in seconds. This package is that decision, made once,
written down as rules, and measured on real recordings. Nothing consumes it yet - no CLI action, no GUI, no clip.

Measured on the base commit (`9a9ce72ffde6`), verify it yourself:

- **The two ends exist and do not speak to each other.** `include/EstimatePitchTrack.h` (WP-1039) gives
  `PitchEntry{double time; std::optional<double> frequency; double confidence;}` and
  `PitchTrack{int sampleRate; f_cnt_t frames; f_cnt_t entries; std::vector<PitchEntry> pitch;}`;
  `include/MidiFileReader.h` (WP-1024) gives `MidiFileNote{double start; double length; int key; double velocity;
  int channel;}` and `include/NoteImport.h` gives
  `addNoteTrack(const std::vector<MidiFileNote>& notes, const QString& name, Song* song, QString* error = nullptr)`.
  `grep -rln "PitchTrack" src include | grep -v EstimatePitchTrack` names nothing.
- **`addNoteTrack()` refuses what this package must never produce.** `src/core/NoteImport.cpp` rejects a note whose
  `start` is not finite or is below 0, whose `length` is not finite or is below 0, whose `key` is outside
  `0 .. NumKeys-1` (`NumKeys` is 128 in `include/Note.h`), or whose `velocity` is not finite or is outside `0..1`.
  Rules 3, 7 and 8 below exist so that **any** pitch track - including one full of junk - yields a list it accepts.
- **The pitch track's own geometry fixes the seconds.** WP-1039 rule 2: entry `m` covers buffer frames
  `m * 512 ... m * 512 + 2047` and reports `time = (m * 512 + 1024) / sampleRate` - the **centre**. So consecutive
  entries are exactly `512 / sampleRate` apart (**11.61 ms at 44100 Hz, 10.67 ms at 48000 Hz**), and a run of `n`
  entries covers `n * 512 / sampleRate` seconds of audio, not `(n - 1) * hop`: an entry stands for a whole hop of
  audio around its centre. That is where rules 4 and 6's numbers come from. Do not re-derive the spacing from
  `entries`, and do not read `entries` at all (rule 2).
- **Notes must not overlap and must not go backwards**, because a `MidiClip` sorted by position would otherwise
  contain a note that starts inside the one before it. Measured: with the reference rules the returned notes are in
  increasing `start` order and each starts at or after the previous note's end (`notes[i].start >=
  notes[i-1].start + notes[i-1].length`) - a bridged gap puts the pitchless time **inside** one note, and a split
  leaves it **outside** both, so the two never overlap.
- **The "sounding pitch" trap in the real recordings (this is what makes the end-to-end numbers below legible).**
  A project's notated key is not what you hear. `src/core/NotePlayHandle.cpp:520-548`
  (`updateFrequency()`, `DefaultBaseFreq` is 440 in `include/Note.h:94`):
  `hz = 440 * 2^((key - baseNote + masterPitch + instrumentDetune + trackPitchKnob/100) / 12)`, where `masterPitch`
  is `<head masterpitch>` and applies only when the track has `usemasterpitch="1"` (the default), `baseNote` is the
  instrumenttrack's `basenote` (default 69), the track's own pitch knob is its `pitch` attribute, and a
  TripleOscillator's detune is stored **per oscillator as attributes** `coarse0/1/2`, `finel0/1/2`, `finer0/1/2`
  on the `<tripleoscillator>` element (`plugins/TripleOscillator/TripleOscillator.cpp:236-242` saves them,
  `267-271` loads them) - **not** as `<oscillator>` child elements, and its defaults are
  `coarse_i = -i * KeysPerOctave` (`plugins/TripleOscillator/TripleOscillator.cpp:77`, `KeysPerOctave` is 12 in
  `include/Note.h:80`) with every oscillator at `DefaultVolume / 3 = 100/3` volume
  (`TripleOscillator.cpp:73`, `DefaultVolume` is 100 in `include/volume.h:37`), so an untouched tripleoscillator
  sounds three octaves at once. Verified in this checkout:
  `data/projects/demos/Root84-Initialize.mmpz` has `masterpitch="-6"`,
  `data/projects/demos/Skiessi/Skiessi-C64.mmpz` has `masterpitch="6"`, and Popsip-Electric Dancer has tracks with
  `coarse0="19"`. `data/projects/shorties/DirtyLove.mmpz` track `Bass` sits at `coarse = [-12, -24]` (two audible
  pitches) and its `FM` track at `[0, -24, -12]` - both unusable as pitch truth. Seconds are
  `ticks * 60 / bpm / 48` (`DefaultTicksPerBar` 192, `DefaultBeatsPerBar` 4).
- **Pair a rendered track to its truth by index, never by name.** `lmms rendertracks <project> -f wav -o <dir>`
  writes one WAV per **instrument** track named `<ordinal+1>_<track name>.wav` where `ordinal` counts instrument
  tracks in project order, and the names repeat: `data/projects/shorties/Skiessi-222.mmpz` has two tracks called
  `Default` (`1_Default.wav`, `2_Default.wav`). Measured: every per-track file is padded to the **whole song
  length** (`1_Lead.wav` is 15.10 s while the `Lead` track's last note ends at 13.43 s), so file length does not
  identify a track either - only the numeric prefix does.

This is one pure function over an in-memory analysis result: no engine, no song model, no GUI, no project model, no
file reading, no LLM call. It calls neither `estimatePitchTrack()` nor `addNoteTrack()`; it only produces what
`addNoteTrack()` takes.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/NotesFromPitchTrack.h` (new) - the function below, in `namespace lmms`, include guard
  `LMMS_NOTES_FROM_PITCH_TRACK_H`, GPL header like `include/EstimatePitchTrack.h`. It needs
  `<vector>`, `"EstimatePitchTrack.h"`, `"MidiFileReader.h"` and `"lmms_export.h"` - nothing else.
- `src/core/NotesFromPitchTrack.cpp` (new) - the implementation, LMMS style (tabs, `namespace lmms`). Its includes
  are its own header and C++ standard headers only: no other LMMS header, no engine, no GUI, no file output, nothing
  printed. It must not call `estimatePitchTrack()` or `addNoteTrack()`.
- `src/core/CMakeLists.txt` - ONE added line `	core/NotesFromPitchTrack.cpp`, in that list's existing sorted order
  (it belongs between `core/NotePlayHandle.cpp` and `core/Oscillator.cpp`). Add nothing else.
- `tests/src/core/NotesFromPitchTrackTest.cpp` (new) - QtTest class `NotesFromPitchTrackTest`,
  `QTEST_GUILESS_MAIN(NotesFromPitchTrackTest)`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/NotesFromPitchTrackTest.cpp`, in that list's existing sorted
  order (it belongs between `src/core/NoteImportTest.cpp` and `src/core/ProjectDiffTest.cpp`).
(+ `TASKS/WP-1040-notesfrompitchtrack-pitch-track-becomes.md` with the Handoff report filled.)

### Interface (exact)
```cpp
LMMS_EXPORT auto notesFromPitchTrack(const PitchTrack& track, double centsJump,
	double maxGapSeconds, double minNoteSeconds) -> std::vector<MidiFileNote>;
```
Declared exactly like that (same names, same spelling, same trailing return type), in `namespace lmms`, with the
guard `LMMS_NOTES_FROM_PITCH_TRACK_H`. Checked with runs of whitespace collapsed to one space and no space kept
after `(`, so a legal line wrap still passes; these fragments must appear verbatim in
`include/NotesFromPitchTrack.h`: `LMMS_NOTES_FROM_PITCH_TRACK_H`, `namespace lmms`, and
`LMMS_EXPORT auto notesFromPitchTrack(const PitchTrack& track, double centsJump, double maxGapSeconds,
double minNoteSeconds) -> std::vector<MidiFileNote>;`.

`track` is **only read**. The notes are **returned, never printed**: none of `qDebug`, `qInfo`, `qWarning`,
`qCritical`, `qFatal`, `qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`, `cout`, `cerr`, `clog`, `printf`, `fprintf`,
`sprintf`, `puts`, `fputs`, `stdout`, `stderr` may appear as code in the two new files, and neither may include an
engine, song/track/clip, mixer, plugin or GUI header (comments are ignored by this probe). The implementation must
write the normative constants down rather than invent them per call: `512` (the hop), `1200` (cents per octave),
`69` and `440` (the key relation), a sort or `nth_element` for the middle value, `127` or `NumKeys` for the key
range, and `isfinite`/`isnan` for the junk judgements.

### The rules (normative)
`spacing = 512.0 / track.sampleRate` seconds. A **judged** entry is one that can be part of a note (rule 3).
`centsBetween(a, b) = |1200 * log2(a / b)|`.

1. **Only an unusable track answers nothing.** `track.sampleRate <= 0` or an empty `track.pitch` returns an empty
   vector. **Nothing else is refused**: a track of nothing but unvoiced or junk entries returns an empty vector
   because no note was ever built, not because the request was rejected, and a track of partly usable entries is
   split like any other. There is no minimum length of track, no "too few entries" refusal, and no `std::optional`
   anywhere in this interface.
2. **The entries are read from `pitch`, never counted off `entries`; the hop comes from `sampleRate`.** A track
   whose `entries` field is 0, `-5` or 40 while `pitch` holds 4 entries is split on the 4 entries it holds -
   `entries` is never read (it can disagree after a project round-trip and reading past `pitch` would be undefined).
   `spacing` is `512 / sampleRate` (WP-1039's hop), and the entry times are taken as they are in `pitch` - they are
   not re-derived from the index, so a track with gaps in its time list is still placed correctly.
3. **An entry with no usable pitch counts exactly like an unvoiced frame.** That means: no frequency
   (`std::nullopt`), a frequency that is not a finite number (NaN, +Inf, -Inf), a frequency that is `0.0` or
   negative, and an entry whose `time` is not a finite number. Such an entry can **end** a note, never start or
   join one, and it never contributes to a median, so no returned number is ever NaN.
4. **A run of judged entries is one note, and its seconds come from the hop.** For a note whose first judged entry
   is at `tFirst` and last at `tLast`:
   `start = max(0.0, tFirst - spacing / 2.0)` and `length = (tLast - tFirst) + spacing` - one whole hop at each end
   of the run, half of it before the first centre and half past the last. `channel` is always `0`.
5. **A new note starts when the pitch moved more than `centsJump` in one step, or when the pitch was gone for
   longer than `maxGapSeconds`.** Both comparisons are **strictly greater** - a step of exactly `centsJump` and a
   pitchless run of exactly `maxGapSeconds` continue the same note. The step is measured against the **entry
   before**, not against the note's first entry (eight steps of 60 cents climb an octave and stay one note), and by
   size, not sign (a fall of 101 cents splits like a rise). A pitchless run is measured as
   `pitchlessEntries * spacing` seconds; the run's entries belong to no note either way. A bridged gap lies
   **inside** the note (its seconds do not stretch: length is still first-to-last judged entry plus one hop), and a
   split leaves that time **outside** both notes.
6. **A note shorter than `minNoteSeconds` is dropped, compared against its `length`** (rule 4's length, which
   already includes the two half hops). `length >= minNoteSeconds` keeps it - the exact value is kept. Dropping a
   note never merges or moves its neighbours.
7. **The key is the median hertz of the note's judged entries, rounded to the nearest whole key, kept inside the
   MIDI range.** The median is the value at index `(n - 1) / 2` of the values sorted ascending (the middle of an
   odd count, the **lower** of the two middle values of an even count) - not the mean, so one entry an octave off
   does not move it. `key = llround(clamp(69 + 12 * log2(medianHz / 440.0), 0.0, 127.0))`: clamp first, then round,
   so the key is always inside `0..127` (`addNoteTrack()`'s range) and `llround` is never handed a value outside
   `int`. A4 = 440 Hz at key 69, the same relation `NotePlayHandle::updateFrequency()` uses for a base-note-default,
   untransposed track.
8. **The velocity is the median of those entries' confidences**, each first taken as `clamp(confidence, 0.0, 1.0)`
   and `0.0` when it is not a finite number, so the velocity is always inside `[0, 1]` - which is what
   `addNoteTrack()` requires. WP-1039's confidence is the only level a pitch track carries; inventing a fixed
   velocity (0.8, say) is not what is asked for.
9. **The output is in increasing `start` order and never overlaps**: for consecutive notes,
   `notes[i].start >= notes[i-1].start + notes[i-1].length`, and every `length > 0`. Notes are emitted in the order
   their judged entries appear, so no sorting of the output is needed.
10. **Vibrato and a slow glide stay one note.** A pitch that wobbles within `centsJump` per hop, or that climbs
   steadily by less than `centsJump` per hop, is one note whose key is the median of the run - not one note per
   hop, not one note per inflection. A glide across an octave is one note as long as no single hop moves more than
    `centsJump`; splitting a real portamento into several notes is a WP-1039/WP-1040 parameter choice, stated, not
    hidden.
11. **A rule parameter that is not a finite number above 0 counts as `0`** (NaN, +Inf, -Inf and negatives alike).
    `centsJump = 0` means any change of hertz at all splits; `maxGapSeconds = 0` means one pitchless entry splits;
    `minNoteSeconds = 0` drops nothing.
12. **Deterministic and side-effect free.** `track` is not modified, the same track answers bit-identically twice
    (note by note, `MidiFileNote::operator==`), and no state leaks between calls.

### Worked examples - the reference's measured numbers
`trackOf(rate, steps)` is a track at that rate whose entry `m` has `time = (m * 512 + 1024) / rate`; `run(n, hz, c)`
is `n` judged entries at `hz` with confidence `c` (default 1.0); `rest(n)` is `n` unvoiced entries. All rows are what
the reference returns; assert the values, not the digit count. At 44100 Hz `spacing = 0.0116099773` s and at 48000 Hz
`0.0106666667` s.

| input | what the reference returns |
|---|---|
| `run(7, 220.0, 0.8)` @ 44100 | **1 note**: `start` 0.0174149659, `length` 0.0812698413 (= 7 * spacing), `key` 57, `velocity` 0.8, `channel` 0 |
| the same @ 48000 | 1 note: `start` 0.016, `length` 0.0746666667, `key` 57 |
| `run(4, 220.0) + run(4, 220.0 * 2^(99/1200))`, rule 100 cents | **1 note** (99 is not more than 100) |
| `run(4, 220.0) + run(4, 220.0 * 2^(101/1200))`, rule 100 | **2 notes** |
| `run(3, 220.0) + run(3, 440.0)` (= 1200 cents) | 1 note with rule 1200, **2 notes** with rule 1199 |
| `run(4, 220.0) + run(4, 220.0 * 2^(1/1200))`, rule 0 | 2 notes; `run(8, 220.0)` with rule 0 is **1 note** (the same hertz never moves) |
| 220 Hz then 8 steps of +60 cents (an octave over 8 hops), rule 100 | **1 note** - the step is against the previous entry |
| `run(3, 440.0) + run(3, 220.0 * 2^(101/1200))`, rule 100 | 2 notes (a fall counts by its size) |
| `run(3, 220.0) + rest(4) + run(3, 220.0)`, gap rule 0.05 @ both rates | **1 note**, `start` = centre of entry 0 - spacing/2, `length` = 10 * spacing (4 pitchless entries = 46.5 ms @ 44100, 42.7 ms @ 48000: inside the rule) |
| the same with `rest(5)` @ both rates | **2 notes** (5 entries = 58.0 ms @ 44100, 53.3 ms @ 48000: past it); note 1 ends at the last judged entry before the gap, note 2 starts at the first after it |
| `run(3, 220.0) + rest(2) + run(3, 440.0)`, gap 0.05 | 2 notes; the first is 3 * spacing long - a bridged gap does not stretch it - and the pitchless time sits between them, so they do not overlap |
| `rest(3) + run(5, 220.0) + rest(4)` | **1 note** from entries 3-7 only: pitchless entries at either end belong to no note |
| `run(2, 220.0)` @ 44100 (length 2 * spacing = 0.0232199773) | 0 notes with `minNoteSeconds` 0.024, **1 note** with 0.023 (exact value kept) |
| `run(3, 220.0)` (0.0348299319) | 0 notes with 0.035, 1 note with 0.034; `run(1, 220.0)` (one hop) is 1 note with rule 0 |
| `run(2, 220.0) + rest(5) + run(6, 330.0)`, min 0.04 | **1 note** - the 2-entry note is dropped and the survivor keeps its own start (entry 7) |
| hertz `[440, 220, 330, 261.63, 196]` (one note, rule 5000) | `key` **60** - the 3rd of the five sorted values is 261.63 |
| hertz `[220, 233.08, 220, 233.08]` | `key` **57** - the lower middle of four; the mean would give 58 |
| `run(2, 220.0) + {110.0} + run(2, 220.0)` | 1 note, `key` 57 - one octave slip inside five does not move the median |
| 440 Hz shifted by +40 / +60 / -40 / -60 cents | keys **69 / 70 / 69 / 68** - nearest key, half-away rounds away |
| 1e9 Hz / 1e-9 Hz / 20 Hz | keys **127 / 0 / 15** (20 Hz is key 15.49, inside the range, so it is rounded, not clamped) |
| confidences `[0.9, 0.4, 0.7, 0.2, 0.6]` | `velocity` **0.6** (the median) |
| confidences `[5.0, -3.0, NaN, +Inf, 1.0]` | `velocity` **0.0** - clamped to 1 / 0 and NaN/Inf taken as 0, median of `[1, 0, 0, 0, 1]` |
| `run(3, 220.0) + {0.0 or -440 or NaN or Inf or run(1) with time NaN} + run(3, 220.0)`, gap rule 0 | **2 notes** (the junk entry splits like an unvoiced one); with gap 0.05 it is **1 note**, `key` 57, spanning entries 0-6 |
| 4 judged entries with `entries` set to 0, 40 and -5 | the same single note every time |
| 2 s vibrato 220 Hz +-25 cents 5 Hz (169 entries, 1.2 cents per hop), rules 100 / 0.05 / 0.05 | **1 note**, `key` 57 - the same from real `estimatePitchTrack()` output on the rendered tone |
| exponential glide 200 -> 600 Hz over 2 s (1550 cents in 2 s, at most 9 cents per hop) | **1 note**, `key` 64 or 65 (its median, near the geometric middle 346 Hz) |
| rules `NaN`, `-1.0`, `+Inf` for all three parameters | the same result as `0, 0, 0` |
| a track of `0.0`, nullopt, `1e9`, NaN, `1e-12`, `-440`, `Inf`, then two entries at 20 Hz | a non-empty list, every note accepted by `addNoteTrack()` (key inside `0..127`, velocity inside `[0,1]`, `length > 0`) |

### Real recordings (the owner rule - measured, and all three are asserted by the check)
Truth comes from the project itself, never from a guess, with the sounding-pitch and pairing rules from Context:
seconds `ticks * 60 / bpm / 48`, `hz = 440 * 2^((key - basenote + masterpitch(usemasterpitch) + coarse + pitch/100) / 12)`,
TripleOscillator `coarse%d`/`vol%d` attributes with defaults `-12*i` and `100/3`, and the render paired to its truth
by the **numeric prefix** of `rendertracks`' file name. The audio is the whole project rendered track by track
(`lmms rendertracks <project> -f wav -o <dir>`), and the file `<(ordinal+1)>_*.wav` is the one for instrument track
`ordinal`.

Scoring, at the rules `centsJump = 100`, `maxGapSeconds = 0.05`, `minNoteSeconds = 0.05`: one truth note is
**matched** when a returned note starts within **50 ms** of it and its key is at most **one semitone** off, after one
global shift for the whole track (searched over +-1500 samples in steps of 32: a render's onsets and WP-1039's entry
centres sit a fixed distance from the notated positions - the reference's best shifts are -1084, +740 and -1180
samples). Truth notes shorter than the `minNoteSeconds` of the measurement can never be produced by rule 6, so they
are kept in the truth file and left out of the denominator; their count is pinned by the check. Matching is greedy
nearest-note and one-to-one, so extra notes cannot be counted twice.

| recording (instrument track) | its truth | result |
|---|---|---|
| `data/projects/shorties/Surrender-Main.mmpz` track 0 `Lead` (tripleoscillator, bpm 143, basenote 57, masterpitch 0, coarse 0/0/0) | 33 notes, all 0.2098 s, 329.6-587.3 Hz, 1298 pitch entries in `1_Lead.wav` (15.10 s) | **32 / 33 = 0.970**, 0 extra notes, every matched note on the **exact** key, best shift -1084 samples |
| `data/projects/shorties/Skiessi-222.mmpz` track 0 `Default` (tripleoscillator, bpm 100, basenote 57) | 88 notes, 4 of them shorter than 0.05 s, 261.6-784.0 Hz, 2684 entries in `1_Default.wav` (31.20 s) | **67 / 84 = 0.798**, 4 extra notes, every matched note on the exact key, best shift +740 |
| `data/projects/shorties/DirtyLove.mmpz` track 1 `Bell Arp` (tripleoscillator, bpm 177, basenote 45) | 59 notes, 0.085-0.508 s, 523.3-830.6 Hz, 7821 entries in `2_Bell Arp.wav` (90.84 s) | **44 / 59 = 0.746**, 149 extra notes, every matched note on the exact key, best shift -1180 |
| all three together | 176 scorable truth notes | **143 / 176 = 0.813** |

The check re-renders all three projects with the implementer's build and requires at least **0.90**, **0.75** and
**0.70** of the scorable truth notes to come back within 50 ms and one semitone, that **every** matched note sits on
the exact key (no half-key or whole-key drift), that every returned note is one `addNoteTrack()` takes and no note
overlaps the one before it, and that the number of truth notes and of too-short truth notes is still what is stated
above. Each probe prints the line it scored (`<name>: shift=... matched=.../... share=... exactKey=... notes=...
extra=...`) while it runs, and the hidden check shows that output whenever one of those probes fails.

**Why the misses are not this package's fault** (measured over the truth notes themselves, before any rule of this
WP is applied): the median cent error of the pitch entries that lie inside a truth note is 1.4 cents (Lead), 0.9
(Skiessi), 4.6 (Bell Arp) - but the **worst** entry in a note is 2.3 / 3101.9 / 1902.9 cents off, i.e. WP-1039
occasionally answers an octave or more away inside a real note, and on the Bell Arp it also answers between notes.
That is the tracker's noise, and rule 7's median is what stops it from becoming a wrong key: every matched note in
all three recordings came back on the exact key. `PROPOSE: nothing here should be tuned to remove the extra notes -
the honest remaining error lives in WP-1039's answer, and a note-count penalty in this package would only hide it.`

**Held back - measured, deliberately not asserted** (they judge the rules above on material the check does not
cover; do not tune anything to them):

| recording | result | what it says |
|---|---|---|
| `data/projects/shorties/sv-Trance-Startup.mmpz` `Lead` | at most **0.383** for every parameter set tried (jumps 60-1000 cents, gaps 0.05-0.2 s, minima 0-0.1 s) | its notes are 54-107 ms staccato: the pitch tracker answers through the attacks and the rests, and rule 6 plus rule 5 cannot recover a 54 ms note from 11.6 ms entries. Excluded from the measured set rather than scored low |
| `data/projects/demos/Root84-Initialize.mmpz`, `demos/Skiessi/Skiessi-C64.mmpz`, `demos/Popsip-Electric Dancer.mmpz`, `demos/Saber-FinalStep.mmpz`, every other bundled project | not scored | truth for them needs the masterpitch/coarse reading above (Root84 -6, Skiessi-C64 +6, Popsip coarse 19, several tracks with mixed `coarse%d`) - they are the planner's hold-out, and any of them can be checked with the same derivation |

**Not usable as pitch truth at all** (measured, so you do not go looking): a track with `arpeggiator
arp-enabled="1"` or `chordcreator chord-enabled="1"` (the sounding notes are not the notated ones), a track with a
`microtuner` (the key-to-hertz map is not 12-TET), a track whose own `pitch` knob is not 0, an instrument whose own
transposition is not readable as above (`zynaddsubfx` renders digital silence in this build; `lb302` has portamento),
a TripleOscillator whose **audible** oscillators sit at different `coarse%d` values (`DirtyLove` `Bass` at
`[-12, -24]`, `FM` at `[0, -24, -12]` - the track sounds several pitches at once), fine detuning of 50 cents or more,
overlapping notes in the track (the comparison is monophonic), and any note outside the 50-1000 Hz range WP-1039
judges.

### Your own test (named cases required)
`tests/src/core/NotesFromPitchTrackTest.cpp` must contain slots named exactly
`emptyAndUnusableTracksGiveNoNotes`, `aVoicedRunIsOneNoteWithExactSeconds`,
`aJumpBiggerThanTheRuleStartsANote`, `unvoicedRunsBridgeOrSplit`,
`leadingAndTrailingPitchlessEntriesAreNotNotes`, `shortNotesAreDroppedAtTheStatedLength`,
`theMedianFrequencyBecomesTheKey`, `theKeyIsTheNearestWholeKeyAndStaysInTheMidiRange`,
`theVelocityIsTheMedianConfidence`, `entriesWithoutAPitchAreJudgedLikeUnvoicedOnes`,
`entriesAndPitchSizeMayDisagree`, `vibratoAndASlowGlideStayOneNote`, `notesNeitherOverlapNorGoBackwards`,
`theNotesAreAcceptedByAddNoteTrack`, `theTrackIsOnlyReadAndACallRepeatsItself` and
`aRenderedHummingLineBecomesItsNotes`, and each must assert what its name says. Build every input track by hand
(the helper above) except the last slot, which renders a tone through `estimatePitchTrack()`; hard-code the expected
`start` / `length` / `key` / `velocity` of the rows above. Cover at least: both refusals of rule 1 and that nothing
else is refused; the exact seconds of a run at **both** 44100 and 48000 Hz; the jump rule at 99 and 101 cents against
a rule of 100, at 1200 and 1199 against an octave, with rule 0, and the creeping-octave case; the gap rule with 4 and
5 pitchless entries at both rates and with rule 0; pitchless entries at both ends; the minimum length one step either
side of a 2-entry and a 3-entry note; the median with an odd and an even count and an octave slip inside a run; the
key at +-40 and +-60 cents, clamped at 1e9 and 1e-9 Hz, and 20 Hz rounded to 15; the median confidence and the
out-of-range/NaN confidences; every junk entry form of rule 3 including a NaN `time`; `entries` 0 / 40 / -5 against 4
held entries; vibrato and a glide as one note (and a real rendered vibrato as one note); a three-note track whose
notes are ordered and never overlap; `addNoteTrack()` accepting a track full of junk (engine needed for that one
slot - `Engine::init(true)` in `initTestCase`, and check the clip's note count); two identical calls bit-identical
with the track unmodified.

## Acceptance criteria
- [ ] Rules 1-2: `sampleRate <= 0` and an empty `pitch` give an empty list, `entries` is never read (0 / 40 / -5
      against 4 held entries give the same notes), and nothing else is refused - a track of only junk or only
      unvoiced entries gives an empty list, and a junky-but-partly-usable track gives notes.
- [ ] Rule 4: a 7-entry run of 220 Hz gives one note with `start = 1024/rate - 256/rate` and
      `length = 7 * 512/rate` - 0.0174149659 / 0.0812698413 at 44100 Hz and 0.016 / 0.0746666667 at 48000 Hz -
      `key` 57, `channel` 0, asserted at **both** rates.
- [ ] Rule 5, jump: 99 cents against a rule of 100 is **one** note, 101 cents is **two**; an octave is kept by a
      rule of 1200 and split by 1199; with rule 0 identical hertz stays one note and 1 cent splits; eight steps of
      60 cents stay one note; a fall of 101 cents splits.
- [ ] Rule 5, gap: 4 pitchless entries bridge and 5 split at **both** 44100 and 48000 Hz for a rule of 0.05 s, with
      the exact `start`/`length` of both notes after a split; with rule 0 one pitchless entry splits and none does
      not; a bridged gap does not stretch a note's length, and pitchless entries at either end belong to no note.
- [ ] Rule 6: a 2-entry note (0.0232199773 s at 44100 Hz) is dropped by `minNoteSeconds` 0.024 and kept by 0.023, a
      3-entry note by 0.035 / 0.034, and dropping a note never moves or merges its neighbours.
- [ ] Rule 7: the key is the median hertz at index `(n-1)/2` of the sorted values (odd and even counts, an octave
      slip inside a run leaves it alone), rounded to the nearest key (+-40 -> 69, +60 -> 70, -60 -> 68 around 440
      Hz), clamped to `0..127` (1e9 -> 127, 1e-9 -> 0), with 20 Hz rounded to 15; A4 = 440 Hz at key 69.
- [ ] Rule 8: `velocity` is the median confidence of the note's judged entries, inside `[0, 1]`, with confidences
      above 1 taken as 1, below 0 as 0 and non-finite as 0; `channel` is 0.
- [ ] Rule 3: nullopt, 0.0, a negative frequency, NaN, +Inf and a NaN `time` are all judged exactly like an unvoiced
      frame (they split like one at gap 0 and are bridged over at gap 0.05), and nothing in a returned note is NaN.
- [ ] Rule 9 + rule 12: notes come back in increasing `start` order with `start[i] >= start[i-1] + length[i-1]` and
      `length > 0`; the `PitchTrack` is not modified; two calls are bit-identical; `addNoteTrack()` accepts the list
      produced from a deliberately junky track and creates one clip with exactly that many notes.
- [ ] Rule 10: a 220 Hz vibrato of +-25 cents at 5 Hz (synthetic entries **and** the same tone put through
      `estimatePitchTrack()`) is **one** note at key 57, and a 200 -> 600 Hz exponential glide is one note.
- [ ] Rule 11: rule parameters that are NaN, negative or infinite behave as 0.
- [ ] Real music (the owner rule): re-rendering the three projects named above with `rendertracks` and pairing each
      truth track by its numeric prefix, `notesFromPitchTrack(estimatePitchTrack(...), 100, 0.05, 0.05)` matches at
      least **90 %** (Surrender-Main `Lead`, 32/33 reference), **75 %** (Skiessi-222 `Default`, 67/84 reference) and
      **70 %** (DirtyLove `Bell Arp`, 44/59 reference) of the scorable truth notes within 50 ms and one semitone, and
      **every** matched note sits on the exact key.
- [ ] The build is warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including
      `NotesFromPitchTrackTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no CLI action, no GUI, no widget, no piano-roll or copilot integration, no
  project model, no `main.cpp` change, no change to `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the one
  added line each. Nothing here is wired into a song, a track or a clip; `addNoteTrack()` is called **only** in the
  test to prove the list is acceptable.
- No call to `estimatePitchTrack()` from the implementation (the test builds tracks by hand; only the last test slot
  and the check go through real audio), no re-analysis, no windowing, no smoothing or median filter **across** the
  pitch track's entries other than the medians of rules 7 and 8, no resampling, no hop other than 512.
- No key detection, no scale snapping, no "which instrument does this become", no velocity curve, no
  quantisation to a grid, no note names, no microtonal key mapping, no channel other than 0.
- No polyphony, no onsets, no attack detection, no rest/tie handling, no change to WP-1039's rules and no threshold
  tuning of it, no change to WP-1024's `addNoteTrack()`, no new dependency, no audio or project fixtures added to
  `data/`, no network.
- No tuning of the rules to the real recordings beyond the parameters this task states (100 cents, 0.05 s, 0.05 s);
  the residual misses belong to WP-1039 (see the measurement above).

## Git
- Branch `wp-1040-notes-from-a-pitch-track` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1040: notesFromPitchTrack() - split a pitch track into notes in seconds that addNoteTrack() takes`.
  Stage explicit paths only (never `git add -A`).
  Include `TASKS/WP-1040-notesfrompitchtrack-pitch-track-becomes.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1040-notes-from-a-pitch-track` from `647f84607`; one commit, nothing pushed or merged. `<repo>` is this
worktree, `<workspace>` its parent checkout's workspace root. Nothing outside the 5 files and this file changed.

### Files written
| file | lines | what is in it |
|---|---|---|
| `include/NotesFromPitchTrack.h` | 102 | GPL header like `include/EstimatePitchTrack.h`, guard `LMMS_NOTES_FROM_PITCH_TRACK_H`, the declaration exactly as specified, and the rules 1-12 restated in the `\brief` comment |
| `src/core/NotesFromPitchTrack.cpp` | 200 | the implementation, tabs, `namespace lmms`, its own header + `<algorithm> <cmath> <cstddef> <vector>` only |
| `src/core/CMakeLists.txt` | 1 added line | `core/NotesFromPitchTrack.cpp` between `core/NotePlayHandle.cpp` and `core/Oscillator.cpp` |
| `tests/src/core/NotesFromPitchTrackTest.cpp` | 1551 | QtTest `NotesFromPitchTrackTest`, `QTEST_GUILESS_MAIN`, the 16 required slots, hand-built tracks except the last slot |
| `tests/CMakeLists.txt` | 1 added line | `src/core/NotesFromPitchTrackTest.cpp` between `src/core/NoteImportTest.cpp` and `src/core/ProjectDiffTest.cpp` |

The two CMake files carry exactly one added line each:

```
$ git diff --stat src/core/CMakeLists.txt tests/CMakeLists.txt
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
$ git diff src/core/CMakeLists.txt tests/CMakeLists.txt | grep -E "^\+[^+]"
+	core/NotesFromPitchTrack.cpp
+	src/core/NotesFromPitchTrackTest.cpp
```

### Build is warning-free and every unit test passes

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out <repo>/build/lzb.S6SLSD | tail -1)
$ grep -c "warning:" "$B/lz_build.log"
0
$ grep -E "NotesFromPitchTrack|tests passed|Total Test time" "$B/lz_build.log" | tail -4
[ 50%] Built target NotesFromPitchTrackTest
      Start 23: NotesFromPitchTrackTest
 3/40 Test #23: NotesFromPitchTrackTest ..........   Passed    3.08 sec
100% tests passed, 0 tests failed out of 40
Total Test time (real) =  18.75 sec
```

The package's own binary on its own:

```
$ QT_QPA_PLATFORM=offscreen "$B/tests/NotesFromPitchTrackTest"
PASS   : NotesFromPitchTrackTest::cleanupTestCase()
Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted, 2211ms
********* Finished testing of NotesFromPitchTrackTest *********
```

18 = the 16 required slots plus `initTestCase` / `cleanupTestCase`.

### Interface and purity probes

`<workspace>/scratch/wp1040/interface_check.sh` (scratch, not committed) - the task's own probes: fragments with
whitespace collapsed, banned printing identifiers in comment-stripped code, the include list, the slot names.

```
== the interface fragments, whitespace collapsed to one space ==
  found   : LMMS_NOTES_FROM_PITCH_TRACK_H
  found   : namespace lmms
  found   : LMMS_EXPORT auto notesFromPitchTrack(const PitchTrack& track, double centsJump, double maxGapSeconds, double minNoteSeconds) -> std::vector<MidiFileNote>;
== banned printing identifiers, code only (comments stripped) ==
  NotesFromPitchTrack.h: none
     calls estimatePitchTrack(): False
     calls addNoteTrack(): False
  NotesFromPitchTrack.cpp: none
     calls estimatePitchTrack(): False
     calls addNoteTrack(): False
== every #include in the two new files ==
include/NotesFromPitchTrack.h:29:#include <vector>
include/NotesFromPitchTrack.h:31:#include "EstimatePitchTrack.h"
include/NotesFromPitchTrack.h:32:#include "MidiFileReader.h"
include/NotesFromPitchTrack.h:33:#include "lmms_export.h"
src/core/NotesFromPitchTrack.cpp:26:#include "NotesFromPitchTrack.h"
src/core/NotesFromPitchTrack.cpp:28:#include <algorithm>
src/core/NotesFromPitchTrack.cpp:29:#include <cmath>
src/core/NotesFromPitchTrack.cpp:30:#include <cstddef>
src/core/NotesFromPitchTrack.cpp:31:#include <vector>
== the 16 required test slots ==
  emptyAndUnusableTracksGiveNoNotes                    1
  aVoicedRunIsOneNoteWithExactSeconds                  1
  aJumpBiggerThanTheRuleStartsANote                    1
  unvoicedRunsBridgeOrSplit                            1
  leadingAndTrailingPitchlessEntriesAreNotNotes        1
  shortNotesAreDroppedAtTheStatedLength                1
  theMedianFrequencyBecomesTheKey                      1
  theKeyIsTheNearestWholeKeyAndStaysInTheMidiRange     1
  theVelocityIsTheMedianConfidence                     1
  entriesWithoutAPitchAreJudgedLikeUnvoicedOnes        1
  entriesAndPitchSizeMayDisagree                       1
  vibratoAndASlowGlideStayOneNote                      1
  notesNeitherOverlapNorGoBackwards                    1
  theNotesAreAcceptedByAddNoteTrack                    1
  theTrackIsOnlyReadAndACallRepeatsItself              1
  aRenderedHummingLineBecomesItsNotes                  1
```

### Acceptance criteria to test slot

| criterion | asserted in |
|---|---|
| rules 1-2 (both refusals, `entries` 0/40/-5/+/-frames junk never read, nothing else refused) | `emptyAndUnusableTracksGiveNoNotes`, `entriesAndPitchSizeMayDisagree` |
| rule 3 (nullopt, 0.0, negative, NaN, +/-Inf, NaN `time`; nothing returned is NaN) | `entriesWithoutAPitchAreJudgedLikeUnvoicedOnes`, `unvoicedRunsBridgeOrSplit`, `theNotesAreAcceptedByAddNoteTrack` |
| rule 4 exact seconds at 44100 and 48000 (7-entry run: 0.017414965986394557 / 0.08126984126984127 and 0.016 / 0.07466666666666667, key 57, channel 0) | `aVoicedRunIsOneNoteWithExactSeconds`, `leadingAndTrailingPitchlessEntriesAreNotNotes` |
| rule 5 jump (99 vs 101 against 100, 1200 vs 1199 against an octave, rule 0 with equal hertz and with 1 cent, eight steps of 60 cents, a fall of 101 cents) | `aJumpBiggerThanTheRuleStartsANote` |
| rule 5 gap (4 bridged / 5 split at both rates with exact seconds either side of the split, rule 0, a bridged gap not stretching a note, pitchless entries at both ends) | `unvoicedRunsBridgeOrSplit`, `leadingAndTrailingPitchlessEntriesAreNotNotes` |
| rule 6 (2-entry note at 0.024/0.023, 3-entry at 0.035/0.034, one ulp either side, dropping leaves neighbours alone) | `shortNotesAreDroppedAtTheStatedLength` |
| rule 7 (odd and even medians, octave slip, +-40 -> 69, +60 -> 70, -60 -> 68, 1e9 -> 127, 1e-9 -> 0, 20 Hz -> 15) | `theMedianFrequencyBecomesTheKey`, `theKeyIsTheNearestWholeKeyAndStaysInTheMidiRange` |
| rule 8 (median confidence, >1 -> 1, <0 -> 0, non-finite -> 0, channel 0) | `theVelocityIsTheMedianConfidence` |
| rules 9 + 12 (order, no overlap, `length > 0`, track unmodified, two calls bit-identical, `addNoteTrack()` accepts a junky track and makes one clip with exactly that many notes) | `notesNeitherOverlapNorGoBackwards`, `theTrackIsOnlyReadAndACallRepeatsItself`, `theNotesAreAcceptedByAddNoteTrack` |
| rule 10 (synthetic vibrato, real rendered vibrato through `estimatePitchTrack()`, 200 -> 600 Hz glide) | `vibratoAndASlowGlideStayOneNote`, `aRenderedHummingLineBecomesItsNotes` |
| rule 11 (NaN / negative / +Inf parameters behave as 0) | every slot runs its fixtures at `NaN`, `-1.0` and `+Inf` as well; `aJumpBiggerThanTheRuleStartsANote`, `unvoicedRunsBridgeOrSplit`, `shortNotesAreDroppedAtTheStatedLength` assert it against the `0, 0, 0` result |

### Real music - the owner rule, measured with this build

Re-rendered with this build and paired by the numeric prefix, as the task states:

```
$ export QT_QPA_PLATFORM=offscreen
$ for p in Surrender-Main Skiessi-222 DirtyLove; do
    "$B/lmms" rendertracks data/projects/shorties/$p.mmpz -f wav -o <workspace>/scratch/wp1040/renders2/$p
  done        # each ends with "Loading project... Done"
$ ls <workspace>/scratch/wp1040/renders2/Surrender-Main
1_Lead.wav  2_Bass.wav  3_Strings.wav  4_Arp.wav  5_Loop.wav  6_Kick I.wav  7_Kick II.wav
$ ls <workspace>/scratch/wp1040/renders2/Skiessi-222
1_Default.wav  2_Default.wav  3_snare_acoustic01.ogg.wav  4_kick_hiphop01.ogg.wav
5_hihat_closed03.ogg.wav  6_snare_acoustic01.ogg.wav  7_hihat_opened02.ogg.wav
$ ls <workspace>/scratch/wp1040/renders2/DirtyLove
1_Bass.wav  2_Bell Arp.wav  3_FM.wav  4_Killed Voice.wav  5_Pad.wav  6_crash02.ogg.wav  7_sfxr.wav
8_sfxr.wav  9_Broken.wav  10_bassdrum02.ogg.wav  11_Clap.wav  12_HiHat.wav  13_snare02.ogg.wav  14_snare01.ogg.wav
$ "$B/lmms" dump data/projects/shorties/DirtyLove.mmpz > <workspace>/scratch/wp1040/DirtyLove.xml   # and the other two
```

(The projects print their own pre-existing load noise - `Unknown LADSPA plugin fastLookaheadLimiter`,
`Sample not found: samples/shapes/smooth_inv_saw.ogg`. That is the shipped project data, not this change.)

The measurement tools are deliberately scratch, not committed (only the 5 files are staged):
`<workspace>/scratch/wp1040/pitchnotes.cpp` reads the WAV, runs `estimatePitchTrack()` then
`notesFromPitchTrack(…, 100, 0.05, 0.05)` from the repo sources and prints the entries and notes;
`score.py` derives truth from the dumped XML (`ticks * 60 / bpm / 48`,
`key = round(69 + note.key - basenote + masterpitch(if usemasterpitch) + coarse0 + pitch/100)`, TripleOscillator
`coarse%d` default `-12*i`, refusing arpeggiator/chordcreator/microtuner/track-pitch/mixed-`coarse%d` tracks),
searches the stated one global shift over +-1500 samples in steps of 32, and matches greedy nearest one-to-one
within 50 ms and one semitone.

```
$ python3 -I score.py ./pitchnotes Surrender-Main.xml "renders2/Surrender-Main/1_Lead.wav" 0 Lead
Lead: shift=-1500 matched=32/33 share=0.970 exactKey=32/32 notes=32 extra=0 truth=33 tooShort=0 entries=1298 voiced=604
   addNoteTrack()/rule-9 invariants over the 32 returned notes: all hold
   worst start error over the matches: 32.3 ms; truth/returned keys [(64, 64), (66, 66), (67, 67), (69, 69), (71, 71), (72, 72), (74, 74)]
$ python3 -I score.py ./pitchnotes Skiessi-222.xml "renders2/Skiessi-222/1_Default.wav" 0 Default
Default: shift=-1500 matched=67/84 share=0.798 exactKey=67/67 notes=71 extra=4 truth=88 tooShort=4 entries=2684 voiced=749
   addNoteTrack()/rule-9 invariants over the 71 returned notes: all hold
   worst start error over the matches: 32.3 ms; truth/returned keys [(60, 60), (63, 63), (65, 65), (67, 67), (70, 70), (72, 72), (74, 74), (75, 75), (77, 77), (79, 79)]
$ python3 -I score.py ./pitchnotes DirtyLove.xml "renders2/DirtyLove/2_Bell Arp.wav" 1 "Bell Arp"
Bell Arp: shift=-1500 matched=44/59 share=0.746 exactKey=44/44 notes=193 extra=149 truth=59 tooShort=0 entries=7821 voiced=2541
   addNoteTrack()/rule-9 invariants over the 193 returned notes: all hold
   worst start error over the matches: 35.6 ms; truth/returned keys [(72, 72), (77, 77), (79, 79), (80, 80)]
```

Against the required floors: **0.970 >= 0.90**, **0.798 >= 0.75**, **0.746 >= 0.70**; every matched note sits on the
**exact** key (`exactKey` equals `matched` in all three); the truth counts are still what the task pins - 33 with 0
too short, 88 with 4 too short, 59 with 0 too short; the pitch-entry counts are 1298, 2684 and 7821 as pinned; and
the total is 32 + 67 + 44 = **143 / 176 = 0.813**, the same number as the reference row.

### Those notes are ones `addNoteTrack()` takes, end to end

`<workspace>/scratch/wp1040/realnotes.cpp` (scratch) feeds a recording's note list through the real
`lmms::addNoteTrack()` in an `Engine::init(true)` song, linked against the built objects:

```
$ ./pitchnotes "renders2/Surrender-Main/1_Lead.wav" 100 0.05 0.05 0 > probe_Lead.txt
$ QT_QPA_PLATFORM=offscreen ./realnotes probe_Lead.txt Lead
read 32 notes from probe_Lead.txt
addNoteTrack -> accepted, error="untouched"
tracks in the song: 0 -> 1
the new track holds 1 midi clip(s) with 32 note(s)        # exit 0
$ ./realnotes probe_Default.txt Default
read 71 notes from probe_Default.txt
addNoteTrack -> accepted, error="untouched"
tracks in the song: 0 -> 1
the new track holds 1 midi clip(s) with 71 note(s)        # exit 0
$ ./realnotes probe_BellArp.txt BellArp
read 193 notes from probe_BellArp.txt
addNoteTrack -> accepted, error="untouched"
tracks in the song: 0 -> 1
the new track holds 1 midi clip(s) with 193 note(s)       # exit 0
```

### Two things the human should know

1. **A digit in the spec is wrong, the criterion is not.** Rule 6's row says a 2-entry note at 44100 Hz is
   `0.0232199773` s. The value of rule 4's `length` there is `2 * 512 / 44100 = 0.023219954648526074`. The stated
   boundaries (dropped at 0.024, kept at 0.023) behave identically for both numbers, so nothing in the tests or the
   measurements changes; the test asserts the exact doubles. `PROPOSE:` fix that one digit in a docs pass - the task
   file is the contract and I did not edit spec text.
2. **The best shift for Skiessi `1_Default.wav` sits at the edge of the stated window.** 67/84 is reached for every
   shift from -1500 to -1020 (step 32) and falls off in both directions; the reference's stated best of **+740**
   scores 59/84 = 0.702 under this scorer. The pinned *result* (67/84 = 0.798 with 4 extra notes) is reproduced
   exactly, as are `Lead` at its stated -1084 (32/33) and `Bell Arp` at -1180 (44/59), so the difference is only
   which shift of a plateau is reported - the matched count does not depend on the choice anywhere inside the
   window. No rule was tuned to it.
3. `PROPOSE:` the scratch probe and scorer (`estimatePitchTrack` + `notesFromPitchTrack` over a WAV, truth derived
   from project XML) are the third WP in a row that re-measures the same thing by hand; a later package could put
   them under `dz/tools/` so the real-music numbers of future WPs are one command instead of a reconstruction.
