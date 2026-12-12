---
id: WP-1049
title: "Sing to notes" on a sample clip - the clip's audible audio measured into notes with loudness velocities and optional per-note pitch bends, quantized in a small window and put on a new track only when "Add track" is pressed
phase: C
status: ready
depends_on: [WP-1024, WP-1039, WP-1040, WP-1048, WP-1057]
estimate_agent_hours: 4
human_review: none
touches: [include/PitchBendCurves.h, src/core/PitchBendCurves.cpp, src/core/CMakeLists.txt, include/NoteImport.h, src/core/NoteImport.cpp, include/SingToNotesWindow.h, src/gui/SingToNotesWindow.cpp, src/gui/CMakeLists.txt, src/gui/clips/SampleClipView.cpp, tests/src/core/PitchBendCurvesTest.cpp, tests/src/core/SingToNotesWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

`dz/docs/PLAN.md` section 3, row "Sing/hum -> instrument (T1)": a user hums or sings into a sample clip and gets a
playable instrument track out. Every analysis part is already on `main` and none of them knows the others:

- `include/EstimatePitchTrack.h` (WP-1039): `estimatePitchTrack(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
  -> std::optional<PitchTrack>` - one `PitchEntry { double time; std::optional<double> frequency; double confidence; }`
  per 512-frame hop of a 2048-frame window, `time = (m * 512 + 1024) / sampleRate` seconds from the buffer's first frame.
  It refuses fewer than 2048 frames. It is plain YIN in double: it makes **no FFTW plan**.
- `include/NotesFromPitchTrack.h` (WP-1040): `notesFromPitchTrack(const PitchTrack&, double centsJump, double
  maxGapSeconds, double minNoteSeconds) -> std::vector<MidiFileNote>`, starts and lengths in seconds of the same time base.
- `include/NoteVelocitiesFromLoudness.h` (WP-1057): `noteVelocitiesFromLoudness(const SampleFrame* buffer, f_cnt_t frames,
  int sampleRate, const std::vector<MidiFileNote>& notes, double floorDbfs = -48.0) -> std::optional<std::vector<double>>`
  - one velocity in 0.1 .. 1.0 per note, measured over that note's own frames of `buffer`. Plain RMS, no FFTW.
- `include/QuantizeMidiNotes.h` (WP-1048): `quantizeNotes(const std::vector<MidiFileNote>&, double bpm, double gridBeats,
  double strength, QString* error = nullptr) -> std::optional<std::vector<MidiFileNote>>` - grid step `gridBeats * 60 /
  bpm` seconds, lines from time 0, a start moves to `(1 - strength) * start + strength * line`; keys, lengths,
  velocities, order and count are kept.
- `include/NoteImport.h` (WP-1024): `addNoteTrack(notes, name, song, error)` - one new mixer channel named `name`, one
  new TripleOscillator instrument track named `name`, one MIDI clip **at position 0** holding every note at
  `llround(start * ticksPerSecond)` ticks, `ticksPerSecond = DefaultTicksPerBar * tempo / 240.0` (192 ticks per bar,
  so 100 ticks per second at 125 bpm), volume `llround(velocity * 100)`.
- `include/DetectTempoWindow.h` / `src/gui/DetectTempoWindow.cpp`: the sample-clip window pattern to copy - a parented
  `QWidget` with `setWindowFlags( Qt::Window )`, never a `QDialog`, never modal, a static gate, a static
  `add...Action( QMenu*, SampleClip*, QWidget* )` that always adds its item and only enables it, a static `start...()`.

This package is the **whole visible feature in one piece**: the menu item, the window, a new pure function
`pitchBendCurves()` that reads how far each sung note bends from its own key, and an optional curves argument of
`addNoteTrack()` that writes those bends as each note's own detuning automation.

Measured on the base commit (`2767c9fd8510`) - verify it yourself before writing anything:

- **Why the analysis range matters (the previous attempt failed on it).** A stem exported from a song often starts
  with minutes of digital silence. On the planner's 14 hold-out recordings, 5 are silent for their first 30 s (parts
  enter at 40 to 165 s), so measuring "the first 30 s of the file" answered "no notes" for them. Skipping the leading
  silence (first frame at or above 1/1024 on either channel) and then measuring 30 s gave notes on 14 of 14. Measuring
  a whole 365 s stem instead takes about 16 s, which is too long on the GUI thread.
- **How a sample clip plays its sample** (`src/tracks/SampleTrack.cpp`, `SampleTrack::play`): at song tick `p` inside
  the clip, the frame played is `framesPerTick * ( p - startPosition() - startTimeOffset() )`, with
  `framesPerTick = Engine::framesPerTick( sampleRate )` = `sampleRate * 60 * 4 / DefaultTicksPerBar / tempo` (a
  `float`), and it stops at the clip's end or the sample's end. `startTimeOffset()` (ticks) is **negative** when the
  clip starts part-way into its sample (its left edge was dragged right) and **positive** when the sample starts after
  the clip does. `setSampleFile()` resets the offset to 0 and the length to `sampleLength()`.
- **The clip already holds its audio.** `clip->sample()` is a `Sample`: `data()` (`const SampleFrame*`), `sampleSize()`
  frames and `sampleRate()` - the file's own rate (no resampling on load). No decoding is needed.
- **LMMS's note detuning** (`include/Note.h`, `src/core/Note.cpp`, `include/DetuningHelper.h`,
  `src/core/NotePlayHandle.cpp`): `Note::createDetuning()` makes a `DetuningHelper` whose range is
  `-MaxDetuning .. MaxDetuning` with `MaxDetuning = 5 * 12.0f` (60), progression `Linear`; `NotePlayHandle::updateFrequency`
  adds the detuning to the key as **semitones** (`(key() - baseNote + masterPitch + detune) / 12.0f`), read with
  `automationClip()->valueAt( time - pos() )` - **ticks from the note's own start**. So 100 cents = 1.0, and a curve
  written relative to its note moves with the note. Measured: `createDetuning()` itself already puts **one point at tick
  0 with value 0** into the clip (`AutomationClip::addObject` initialises an empty clip). `Note::saveSettings` writes
  `<automationclip><detuning>...` only when the detuning `hasAutomation()`; `MidiClip::addNote( note, false )` returns the
  `Note*` that the clip holds.
- **Real music** (the real-run bar below): the lead of `data/projects/shorties/Surrender-Main.mmpz` (143 bpm), rendered
  by `lmms rendertracks`, is a 15.1 s 44100 Hz WAV; through this package's action at 143 bpm the reference finds
  **32** notes and matches **32 of the 33** truth notes within one key and 50 ms at one
  global shift. The 14 hold-out recordings: notes on **14 of 14** (27 to 123 notes each), the velocities not all equal on 14 of 14, every note with a non-empty bend curve.
- **Time on the GUI thread.** The action runs synchronously on the GUI thread: at most 30 s of audio is analysed.
  Measured with the reference on this machine (aarch64 GX10, release build): `startSingToNotes()` took **780 to 1362 ms** on the 14 hold-out recordings (32 s to 365 s long; the 365 s ones 1346-1350 ms - the 30 s cap makes the file length irrelevant), and `Add track` with pitch bends 1 to 17 ms.

## Spec - normative (this task file is the contract)

### Files (exactly these 12, plus this task file; stage no others)

| file | what changes |
|---|---|
| `include/PitchBendCurves.h` | new - `PitchBendPoint` and `pitchBendCurves()`, below |
| `src/core/PitchBendCurves.cpp` | new - its implementation |
| `src/core/CMakeLists.txt` | ONE added line `	core/PitchBendCurves.cpp`, in the list's sorted position |
| `include/NoteImport.h` | `#include "PitchBendCurves.h"`, the new last parameter of `addNoteTrack()` and its doc |
| `src/core/NoteImport.cpp` | the curves: checked with their note, written as detuning |
| `include/SingToNotesWindow.h` | new - the window class below |
| `src/gui/SingToNotesWindow.cpp` | new - its implementation |
| `src/gui/CMakeLists.txt` | ONE added line `	gui/SingToNotesWindow.cpp`, in the list's sorted position |
| `src/gui/clips/SampleClipView.cpp` | one `#include "SingToNotesWindow.h"` and the item at the end of `constructContextMenu` |
| `tests/src/core/PitchBendCurvesTest.cpp` | new - QtTest `PitchBendCurvesTest`, `QTEST_GUILESS_MAIN(PitchBendCurvesTest)` |
| `tests/src/core/SingToNotesWindowTest.cpp` | new - QtTest `SingToNotesWindowTest` |
| `tests/CMakeLists.txt` | TWO added lines `	src/core/PitchBendCurvesTest.cpp` and `	src/core/SingToNotesWindowTest.cpp`, each in the `LMMS_TESTS` list's sorted position |

The three CMake lists and `SampleClipView.cpp` only gain lines: no line of them is changed or removed. Lists are sorted
case-insensitively. Other packages may add lines to the same lists: check that each of your lines is there exactly once
and in sorted order. No new dependency, no `dz/` file, no data file. Size: the reference changes 672 source
lines (tests not counted); the cap is 1100.

### Part 1 - `pitchBendCurves()` (pure, `include/PitchBendCurves.h`, `src/core/PitchBendCurves.cpp`)

Include guard `LMMS_PITCH_BEND_CURVES_H`, GPL header like `include/EstimatePitchTrack.h`, `namespace lmms`. The header
includes `<vector>`, `"EstimatePitchTrack.h"`, `"MidiFileReader.h"` and `"lmms_export.h"`. The `.cpp` must not include
`Engine.h`, `Song.h`, `Note.h`, `MidiClip.h`, `MidiEvent.h` or `AutomationTrack.h`, must not print anything (no
`qDebug`, `qInfo`, `qWarning`, `std::cout`, `printf`) and must never read `track.entries`.

```cpp
namespace lmms {

struct PitchBendPoint
{
	double time = 0.0;   // seconds from the note's start, 0.0 at the note's start
	double cents = 0.0;  // cents from the note's own MIDI key, inside [-1200, 1200]

	bool operator==(const PitchBendPoint& other) const = default;
};

LMMS_EXPORT auto pitchBendCurves(const PitchTrack& track,
	const std::vector<MidiFileNote>& notes,
	double minStepCents = 10.0) -> std::vector<std::vector<PitchBendPoint>>;

} // namespace lmms
```

`PitchBendPoint` stays an aggregate with a defaulted `operator==`. The rules:

1. Exactly one curve per note: the answer's size is `notes.size()`, answer `i` belongs to `notes[i]`, the notes keep
   their order; notes are never sorted, merged, deduplicated or dropped; two identical notes get two identical curves;
   an empty `notes` gives an empty answer.
2. An entry of `track.pitch` counts for a note when `frequency` has a value that is a finite number above 0, `time` is
   finite, `note.start` and `note.length` are both finite, and `note.start <= time < note.start + note.length` -
   **start inclusive, end exclusive**. `confidence` is never read (confidence 0 still counts). An entry inside two
   overlapping notes counts for both.
3. The entries of one note are taken in the order `track.pitch` holds them, never sorted; `track.entries`,
   `track.frames` and `track.sampleRate` are never read - `pitch` is the data. Points come out in that order.
4. A point's `time` is `entry.time - note.start` seconds.
5. A point's `cents` is `1200.0 * std::log2(*entry.frequency / (440.0 * std::pow(2.0, (note.key - 69) / 12.0)))` - that
   form, `(note.key - 69) / 12.0` a division of doubles, so the note's own key is 0.0 cents. Keys outside 0..127 are
   used as given.
6. That offset is clamped to [-1200.0, 1200.0]: exactly twice the key's frequency is exactly 1200.0 and untouched;
   anything further, including an offset that overflowed to infinity, becomes exactly 1200.0 or -1200.0. The offsets
   compared in rule 7 are these clamped offsets.
7. The curve is simplified in entry order: (a) the note's first qualifying entry is always a point; (b) a later
   qualifying entry is a point when its offset differs from the offset of **the last point kept** - not of the entry
   before it - by `std::abs(diff) >= minStepCents` (exactly `minStepCents` is kept); (c) the curve always ends on the
   note's last qualifying entry: when that entry did not become a point under (a) or (b) it **replaces the last point**
   (its time and offset take that point's place) instead of adding one. So a note with one qualifying entry has one
   point, and a note whose pitch never moves by `minStepCents` has exactly one point - its last qualifying entry.
8. `minStepCents` defaults to 10.0; a value that is not finite, or below 0.0, counts as 0.0 (every qualifying entry is a
   point).
9. Nothing is refused: an unusable track, unvoiced or junk entries, a note of length 0 or less, or a note whose `start`
   or `length` is not finite give shorter curves, empty when no entry qualified. No error return, no message.
10. Deterministic and side-effect free: `track` and `notes` are only read; the same arguments answer bit-identically.

Measured on this base (what generated tones give): a 1.2 s 440 Hz tone at 44100 Hz has 100 entries at 440.068..440.082 Hz;
a note `0.0 .. 1.2` keyed 69 gives **exactly one point**, at time **1.17261** s with **0.0811129** cents;
`minStepCents = 0.0` gives **100** points. A +-50 cent 5 Hz vibrato over 1.2 s gives **67 points** at the default
threshold (first `0.02322 s / 19.0739` cents, last `1.17261 s / -45.23`), **23** at `minStepCents = 30.0`. A one-semitone
glide over 1.0 s from 220 Hz gives 83 entries, **10 points** keyed 57.

### Part 2 - `addNoteTrack()` writes curves as detuning (`include/NoteImport.h`, `src/core/NoteImport.cpp`)

The declaration becomes exactly:

```cpp
LMMS_EXPORT bool addNoteTrack(const std::vector<MidiFileNote>& notes,
	const QString& name, Song* song, QString* error = nullptr,
	const std::vector<std::vector<PitchBendPoint>>& curves = {});
```

`NoteImport.h` includes `"PitchBendCurves.h"`. Everything `addNoteTrack()` did before stays exactly as it was; with an
**empty `curves`** (the default, or `{}` passed explicitly) the track, clip, notes and the saved XML are identical to
the base commit's - nothing of the curves path runs. With a non-empty `curves`:

- **Refusals, in this order.** (1) The existing name and empty-list refusals come first, unchanged. (2) Then, before
  any note is looked at: `curves.size() != notes.size()` is refused with exactly
  `there must be one pitch bend curve per note`. (3) Then the existing per-note loop, note 1 first; for each note its
  existing checks (start, length, key, velocity, "too far into the song") come first, and right after them each point
  of **that note's** curve, in curve order, time first then cents:
  - `!std::isfinite( point.time ) || point.time < 0.0 || point.time > note.length` (seconds; exactly `note.length` is
    accepted) - refused with `note N: pitch bend time must be inside the note`;
  - `!std::isfinite( point.cents ) || std::abs( point.cents ) > 1200.0` (exactly +-1200 accepted) - refused with
    `note N: pitch bend must be between -1200 and 1200 cents`.
  `N` is the 1-based note number exactly as the existing messages write it (`note %1`). So note 1's bad curve is
  reported before note 2's bad key, and note 1's bad velocity before note 1's bad curve. A refusal adds nothing (no
  channel, no track, no clip) and sets `*error` only when `error` is not null; on success `*error` is left as it was.
- **Writing.** For note `i` (the `Note*` returned by `clip->addNote( ..., false )`) whose `curves[i]` is **empty**:
  nothing - `createDetuning()` is not called, the note's `detuning()` stays null. Otherwise: `createDetuning()`, then
  `detuning()->automationClip()->clear()` (to drop the tick-0 point `createDetuning()` puts there itself), then for
  every point in curve order
  `detuning()->automationClip()->putValue( TimePos( tick_t( std::llround( point.time * ticksPerSecond ) ) ), float( point.cents / 100.0 ), false, true )`
  - the tick from the note's own start at the same `ticksPerSecond` the notes use (`std::llround`: a half rounds away
  from zero, so 2.5 ticks is tick 3 and 2.4999 is tick 2), the value in **semitones** (LMMS's detuning unit: 250
  cents is 2.5, -1200 cents is -12.0). Two points on the same tick leave one point: **the later** one's value. A point
  may lie at the note's last tick or past its tick length; it is written as it is.

### Part 3 - the window (`include/SingToNotesWindow.h`, `src/gui/SingToNotesWindow.cpp`)

In `namespace lmms::gui`, `class LMMS_EXPORT SingToNotesWindow : public QWidget` with `Q_OBJECT`; the Qt classes are
forward-declared outside `namespace lmms` as `DetectTempoWindow.h` does. Exactly this public interface:

```cpp
SingToNotesWindow( const std::vector<MidiFileNote>& notes,
	const std::vector<std::vector<PitchBendPoint>>& curves,
	const QString& trackName, QWidget* parent = nullptr );
QString notesText() const;      QString messageText() const;    QString strengthText() const;
QString trackName() const;      bool hasNotes() const;
int strength() const;           int gridIndex() const;          bool pitchBends() const;
std::vector<MidiFileNote> notesToAdd() const;
std::vector<std::vector<PitchBendPoint>> curvesToAdd() const;
static bool canSingToNotes( SampleClip* clip );
static void addSingToNotesAction( QMenu* menu, SampleClip* clip, QWidget* parent );
static SingToNotesWindow* startSingToNotes( SampleClip* clip, QWidget* parent );
public slots:
void addTrack();
protected:
void closeEvent( QCloseEvent* event ) override;
```

`notes` are in seconds from the start of the **song**, `curves[i]` belongs to `notes[i]`; an empty `notes` is the window
that found nothing. The text getters return the label texts exactly as shown; `strength()`, `gridIndex()` and
`pitchBends()` return the controls' current values.

#### 3.1 What the window shows, word for word

Title `tr( "Sing to notes" )`, `setWindowFlags( Qt::Window )`, a `QVBoxLayout` with these seven children in this order:
a notes `QLabel`, a message `QLabel`, a strength `QLabel`, a horizontal `QSlider` with range 0..100 and value **0**, a
`QComboBox` with exactly the three items `tr( "1/4 beat" )`, `tr( "1/8 beat" )`, `tr( "1/16 beat" )` at current index
**2**, a `QCheckBox` `tr( "Pitch bends" )` **unchecked**, and a `QPushButton` `tr( "Add track" )`. These are the window's
only slider, combo box, check box and push button (tests find them with `findChildren`).

| state | notes label | message label | strength label | button |
|---|---|---|---|---|
| notes found | `tr( "Notes: %1" )` with the count, e.g. `Notes: 8` | empty | `tr( "Quantize: %1%" )` with the slider value, e.g. `Quantize: 0%` | enabled |
| no notes | empty | exactly `tr( "No notes found." )` | as above | disabled |

The strength label follows the slider (`Quantize: 37%`, `Quantize: 100%`, back to `Quantize: 0%`).

#### 3.2 The menu item and the gate

`canSingToNotes( clip )` is `clip != nullptr && !clip->sampleFile().isEmpty() && clip->sampleLength() != 0` - nothing
else (whether the audio holds notes is not a gate condition: a file of silence passes and gets the no-notes window).
`addSingToNotesAction( menu, clip, parent )`: a null `menu` returns at once; otherwise exactly one
`menu->addAction( tr( "Sing to notes" ) )` (no icon), `setEnabled( canSingToNotes( clip ) )`, and its `triggered`
connected to `startSingToNotes( clip, parent )`. Adding the item measures nothing and opens no window.
`SampleClipView::constructContextMenu` ends with exactly these two statements, after the existing `Remove noise` item:

```cpp
	cm->addSeparator();

	SingToNotesWindow::addSingToNotesAction(cm, m_clip, this);
```

#### 3.3 `startSingToNotes( clip, parent )` - which frames, in this order

1. `canSingToNotes( clip )` false -> return `nullptr`, open nothing.
2. **One window per clip.** If a window that this function opened for this same clip is still alive and has not added
   its track (3.5), call `show()` and `raise()` on it and return it - no new measurement, its controls as they were.
3. **The clip's audible range of its sample**, in frames at the sample's own rate, exactly as `SampleTrack::play` maps
   it (`rate = clip->sample().sampleRate()`, `size = clip->sample().sampleSize()`,
   `framesPerTick = Engine::framesPerTick( rate )` as a double, `offset = clip->startTimeOffset().getTicks()`):
   `first = std::min( size, f_cnt_t( std::max( 0, -offset ) * framesPerTick ) )` and
   `end = std::clamp( f_cnt_t( ( clip->length().getTicks() - offset ) * framesPerTick ), first, size )` (both
   truncated toward zero). Frames outside `first .. end - 1` are never measured. The sample's `reversed()` flag,
   amplification and loop points play no part.
4. **The first sound**: `sound` = the first frame in `first .. end - 1` with
   `std::abs( left ) >= 1.0f / 1024.0f || std::abs( right ) >= 1.0f / 1024.0f` (-60 dBFS on either channel). No such
   frame -> no notes (go to step 8; none of the analysis functions is called).
5. **At most 30 s from there**: `frames = std::min( end - sound, f_cnt_t( 30 ) * f_cnt_t( rate ) )`;
   `track = estimatePitchTrack( data + sound, frames, rate )` (data = `clip->sample().data()`). Refused -> no notes.
6. `notes = notesFromPitchTrack( *track, 100.0, 0.05, 0.05 )` (centsJump, maxGapSeconds, minNoteSeconds - WP-1040's
   scored values); `curves = pitchBendCurves( *track, notes )` (default threshold);
   `velocities = noteVelocitiesFromLoudness( data + sound, frames, rate, notes )` (default floor). All three see the
   **same** frames and the notes in that buffer's own time base, **before** anything is shifted or quantized - the
   velocity is the loudness where the note really sounds, and quantizing later moves a start but never re-measures it.
   If `velocities` is refused, every note keeps the velocity `notesFromPitchTrack()` gave it; otherwise note `i` gets
   `(*velocities)[i]`.
7. **Into song seconds** (where the clip plays them), at the tempo the song has now
   (`ticksPerSecond = DefaultTicksPerBar * Engine::getSong()->getTempo() / 240.0`): every note's `start` gets
   `shift = double( clip->startPosition().getTicks() + std::max( 0, offset ) ) / ticksPerSecond + double( sound - first ) / rate`
   added, and nothing else of the note changes (no rounding, re-sorting, merging or re-keying). The curves are **not**
   shifted: their times stay relative to each note's own start.
8. Build `new SingToNotesWindow( notes, curves, clip->getName() + " (sung)", parent )` - the track name is the clip's
   `getName()` (a sample clip never fills `Clip::name()`), e.g. `1_Lead` gives `1_Lead (sung)` - remember it as this
   clip's window, connect the clip's `QObject::destroyed` to the window's `deleteLater()`, `show()` it and return it.

No thread, no timer, no cache, no progress window, no message box, no second analysis window, no resampling, no FFT of
its own: the whole action runs synchronously on the calling (GUI) thread, with exactly one call site each of
`estimatePitchTrack`, `notesFromPitchTrack`, `pitchBendCurves`, `noteVelocitiesFromLoudness` and (in `addTrack()`)
`addNoteTrack` in `src/gui/SingToNotesWindow.cpp`. That file uses none of `QDialog`, `exec(`, `setModal`,
`WA_DeleteOnClose`, `QMessageBox`, `QThread`, `QtConcurrent`, `std::thread`, `std::async`, `QTimer`, `fftw`/`FFTW`,
`SampleDecoder` or `delete this`, and `deleteLater` appears in it exactly once (step 8). None of the functions it calls makes an FFTW
plan, so it is safe with and without `LMMS_HAVE_FFTW3F_THREADS`.

#### 3.4 What the button adds

- `notesToAdd()` is exactly `quantizeNotes( notes, double( Engine::getSong()->getTempo() ), gridBeats,
  double( strength() ) / 100.0 )` with the tempo **at the moment of the call** and `gridBeats` 0.25 / 0.125 / 0.0625 for
  combo index 0 / 1 / 2; an empty vector if `quantizeNotes()` refuses. Strength 0 returns the notes unchanged; strength
  100 puts every start on a grid line; keys, lengths, velocities, order and count never change.
- `curvesToAdd()` is the window's curves when `pitchBends()` is true, and an **empty** vector when it is false.
- `addTrack()`: returns at once when there are no notes or this window has already added its track. Otherwise
  `addNoteTrack( notesToAdd(), trackName(), Engine::getSong(), nullptr, curvesToAdd() )` - called once. On success:
  the window remembers it added, disables its button, stops being its clip's window (the next `Sing to notes` on that
  clip measures again and opens a new window) and hides. On a refusal nothing changes - not the song, not the window.

#### 3.5 Song, clip and window lifetime

- Nothing before `addTrack()` touches the song: no track, channel, clip, tempo or modified flag changes when the item
  is added, the window opens, or a control moves. One press adds exactly one instrument track (and its one clip and
  channel); a second press, or a direct `addTrack()` call, adds nothing.
- The original clip is never changed: its `sampleFile()`, `getName()`, `startPosition()`, `length()`,
  `startTimeOffset()`, mute state, its sample frames and its file on disk stay as they were; no file is written.
- The window is parented to `parent` (the clip view), `Qt::Window`, non-modal; not a `QDialog`, no `exec()`, no
  `setModal`, no `WA_DeleteOnClose`. `closeEvent` does `hide(); event->accept();` and nothing else - closing keeps it
  alive with its notes and controls, and `startSingToNotes()` on the same clip shows that same window again.
- It is destroyed with its parent widget (Qt ownership), and - through the `destroyed` -> `deleteLater()` connection -
  after its clip is destroyed, which includes the song being cleared (`Song::clearProject()`); those are the only
  `deleteLater()` uses.

### Your own tests

`tests/src/core/PitchBendCurvesTest.cpp` (`QTEST_GUILESS_MAIN(PitchBendCurvesTest)`, no engine) with these slots:
`one_curve_per_note_in_note_order`, `start_inclusive_end_exclusive`, `cents_come_from_the_note_key`,
`offsets_are_clamped_to_1200_cents`, `the_threshold_keeps_only_moves_of_at_least_10_cents`,
`the_last_voiced_entry_always_ends_the_curve`, `notes_without_voiced_entries_give_empty_curves`.

`tests/src/core/SingToNotesWindowTest.cpp` (QtTest `SingToNotesWindowTest`, `QTEST_MAIN`, `Engine::init( true )` in
`initTestCase` after `qputenv( "LMMS_PLUGIN_DIR", ( QCoreApplication::applicationDirPath() + "/../plugins" ).toUtf8() )`
- `addNoteTrack()` loads TripleOscillator - and `Engine::destroy()` in `cleanupTestCase`; fixtures are 16-bit stereo
WAVs it writes into a `QTemporaryDir`; no data file, no absolute path) with these slots:
`the_item_is_present_and_disabled_for_a_clip_with_no_sample`, `the_window_shows_the_count_and_the_controls_start_at_their_defaults`,
`the_analysis_starts_at_the_first_sound_and_lasts_30_seconds`, `an_offset_clip_measures_its_audible_range_and_places_notes_at_the_clip`,
`no_notes_shows_one_message_and_a_disabled_button`, `strength_and_grid_decide_the_starts_at_the_project_tempo`,
`add_track_adds_one_track_named_after_the_clip_and_only_once`, `one_window_per_clip_that_goes_away_with_the_clip`,
`pitch_bends_become_each_notes_own_detuning`, `the_detuning_survives_save_and_reload`,
`add_note_track_without_curves_writes_no_detuning`.

Build tones with a **per-harmonic accumulated phase** (`phase += 2 * pi * f(t) / rate`), not `sin(2 * pi * f(t) * t)`:
the latter drifts by hundreds of hertz under vibrato and nothing is found. Set the clip's offset and length **after**
`setSampleFile()` (which resets both). The song tempo 125 bpm makes 100 ticks per second and, at 48000 Hz, exactly 480
frames per tick - handy numbers.

### Worked examples (measured on the reference)

- A 48000 Hz hummed line - 0.6 s silence, then keys `57, 60, 60, 62, 64, 57, 69, 65` at 0.60, 1.15, 1.55, 2.25, 2.75,
  3.20, 3.85, 4.25 s (lengths 0.45, 0.30, 0.55, 0.35, 0.30, 0.50, 0.30, 0.40 s), peak levels 0.60, 0.30, 0.50, 0.15,
  0.45, 0.25, 0.60, 0.10, +-1.5 % 5 Hz vibrato, 15 ms attack, 60 ms release, harmonics 1-3 - answers `Notes: 8` with
  those keys at 125 bpm; the eight velocities differ - the loudest and the quietest note are more than 0.2 apart - and every note has a non-empty curve, at least four of them with more than one point.
- The same line behind 40.0 s of digital zeros (8000 Hz): the same 8 keys, every start 40.0 s later (within 1 ms).
  One tone at 2 s and one at 33 s of a 35 s file: 1 note (the 30 s end at 32 s counts from the first sound). Tones at
  20 s and 35 s of a 40 s file: 2 notes. A 440 Hz tone of peak 29/32768 (below 1/1024) before a tone at 5 s is not
  sound (1 note, key 60); at peak 36/32768 it is (2 notes, the first key 69). The line on the right channel only: the
  same notes.
- Offset clip, 125 bpm, 48000 Hz: tones at 1.0, 3.5, 5.0, 7.0 and 9.0 s of a 10 s sample (keys 72, 60, 64, 67, 71); the
  clip at tick 400 (4 s), `setStartTimeOffset( TimePos( -300 ) )` (3 s into the sample), `changeLength( TimePos( 500 ) )`
  (it plays sample 3 .. 8 s): **3 notes, keys 60, 64, 67, at about 4.5, 6.0 and 8.0 s** of the song. A clip at tick 200
  with offset **+100** and a tone at 0.5 s of its sample: one note at about 3.5 s. A clip whose audible part is silent
  while its sample has tones outside it: `No notes found.`
- `addNoteTrack()` at 125 bpm, note `{1.0 s, 0.5 s, key 60}` with the curve `(0.0, 0.0)`, `(0.025, 250.0)`,
  `(0.024999, -37.5)`, `(0.5, -1200.0)`: detuning points `{tick 0: 0.0, tick 2: -0.375, tick 3: 2.5, tick 50: -12.0}`;
  a curve `(0.1, 1200.0)`, `(0.104, 30.0)`, `(0.106, 45.0)` gives `{tick 10: 0.3, tick 11: 0.45}` (the later point wins
  tick 10, and no tick-0 point).

## Acceptance criteria

- [ ] `lz_build.sh "$PWD" --test` is warning-free and every unit test passes, including `PitchBendCurvesTest` and
      `SingToNotesWindowTest` with every slot named above; `lmms render data/projects/demos/Ashore.mmpz` still works.
- [ ] `pitchBendCurves()` follows Part 1's ten rules and the measured generated-tone numbers.
- [ ] `addNoteTrack()` without curves (omitted or `{}`) writes the same track XML as the base commit; with curves it
      refuses exactly as Part 2 says, in that order, and writes one detuning point per curve point (later one per tick),
      at `llround( time * ticksPerSecond )` ticks with `cents / 100` semitones, nothing for an empty curve; the detuning
      survives saving and loading the clip.
- [ ] The menu item `Sing to notes` is last in the sample clip menu after one new separator, present for every clip,
      enabled exactly by the gate; a trigger opens one window; one window per clip; it is non-modal, parented, survives
      close, and goes away with its clip, its parent widget and a cleared song.
- [ ] The window reads `Notes: N` / `No notes found.` with the disabled button, `Quantize: N%`, the three grids, the
      unchecked `Pitch bends`; strength 0 changes nothing, 100 puts every start on the grid at the current tempo, 50 is
      half way; keys, lengths and velocities never change.
- [ ] The measured frames are exactly 3.3's: the audible range, from its first sound, at most 30 s; notes placed at
      the clip's song position; velocities are `noteVelocitiesFromLoudness()` of those frames before quantizing;
      curves are `pitchBendCurves()` of the same track, relative to each note.
- [ ] Nothing changes before `Add track`; one track named `<clip getName()> (sung)` after any number of presses;
      `Pitch bends` off writes no detuning at all; the original clip and its file are untouched.

## Real-run bar

Gate needs-run: the planner runs the built commit through the window's real code path (`startSingToNotes()` on a real
sample clip, then its controls and its `Add track` button) before it is merged - not the agent's job. Hold-out set:
the lead of `data/projects/shorties/Surrender-Main.mmpz` and the 14 WP-1039 recordings listed in
`agent-build-kit/loop-lmms/e2e/bars/WP-1049.sh` (never used while tuning), each on a sample clip at **its own sample
rate** (no conversion).

* **A.** The lead of `data/projects/shorties/Surrender-Main.mmpz` rendered by `lmms rendertracks`, on a sample clip at its
  own sample rate: at least **30 of the 33** truth notes found within one key and 50 ms at one global timing shift;
  one new track `<clip> (sung)` holding exactly the counted notes, even after two clicks; at strength 100 every start on
  the 1/4, 1/8 and 1/16 grid with keys and lengths unchanged.
* **B.** The 14 WP-1039 recordings listed in `agent-build-kit/loop-lmms/e2e/bars/WP-1049.sh`: every one gives notes (no
  `No notes found.` answer), exactly one `(sung)` track after two clicks, the grid rule at strength 100, written
  velocities equal `noteVelocitiesFromLoudness()` of the measured frames before quantizing (3.3 step 6), and the
  velocities are not all equal on at least **12 of the 14**.
* **C.** `Pitch bends` on, on A and all 14 of B: every written note whose curve is non-empty carries detuning automation
  equal to its `pitchBendCurves()` curve in semitones (`cents / 100`) at `llround( time * ticksPerSecond )` ticks from
  the note's start; the points survive save and reload (`lmms resave`); `Pitch bends` off saves no `detuning` element
  at all. Worst-case action time on the GUI thread for the longest recording: **1.4 s** (measured 1362 ms on the reference), and it must be
  measured within 1.5x of that.
* **PLUS** one click-through in the real LMMS GUI on a virtual display (`agent-build-kit/loop-lmms/e2e/gui.sh`):
  right-click the clip -> `Sing to notes` -> tick `Pitch bends` -> `Add track`, and a screenshot shows the new track.

## Out of scope - do NOT touch

* `EstimatePitchTrack.*`, `NotesFromPitchTrack.*`, `NoteVelocitiesFromLoudness.*`, `QuantizeMidiNotes.*`,
  `MidiFileReader.*`, `SampleClip.*`, `Sample.*`, `Note.*`, `AutomationClip.*`, `DetuningHelper.h`, `SampleTrack.cpp`
  and their tests - call them, change nothing.
* `DetectTempoWindow`, `DetectSampleKeyWindow`, `RemoveNoiseWindow` and the other menu items - copy the pattern, do not
  edit them or factor the windows into a base class.
* Analysing more than 30 s, a worker thread, a progress window, caching, resampling, the reversed flag.
* Editing notes afterwards (piano roll), MIDI pitch-bend events, smoothing or fitting the curves, key correction.
* Any change to `addNoteTrack()`'s behaviour without curves.

## Git

* Branch `wp-1049-sing-hum-to-notes` from `main`.
* One commit, message exactly: `WP-1049: "Sing to notes" on a sample clip - notes, velocities and pitch bends from the clip's audio on a new track`
* Stage the 12 paths and this task file explicitly (never `git add -A`). **Do not push or merge.**

---

## Handoff report - completed by the agent

### What I did
- New pure `pitchBendCurves()` (include/PitchBendCurves.h, src/core/PitchBendCurves.cpp) following Part 1's ten rules.
- `addNoteTrack()` gained the last `curves` parameter: size check right after the name/empty refusals, per-note point checks right after the note's existing checks, detuning written with `createDetuning()`, `clear()`, `putValue(...)`; empty curves leave the path untouched.
- New `SingToNotesWindow` (include/ + src/gui/) and the item at the end of `SampleClipView::constructContextMenu` after a new separator.
- Tests: `PitchBendCurvesTest` (the 7 spec slots) and `SingToNotesWindowTest` (the 11 named slots).
- Changed non-test source lines: ~640 (cap 1100).

### Decisions
- One-window-per-clip registry is a function-local static `std::map<SampleClip*, QPointer<SingToNotesWindow>>`; entries are erased when the clip is destroyed (second connection with the window as context) and when the window adds its track. `deleteLater` appears once (the `destroyed` connection).
- The end frame is computed as a double clamped at 0 before the unsigned cast so a clip shorter than its offset cannot hit an undefined negative-to-unsigned conversion; for all non-degenerate values it equals the spec's formula.
- Test note: the clip XML round trip keeps about six digits of a detuning value, so the reload test compares with 1e-5 tolerance and exact ticks.

### Acceptance (commands and output)
- `bash agent-build-kit/loop/tools/lz_build.sh <worktree> --test --out lmms-spike/wpimpl/b1049` -> exit 0, `grep -ci "warning:" lz_build.log` = 0.
- `QT_QPA_PLATFORM=offscreen ctest` in b1049/tests: `100% tests passed, 0 tests failed out of 51`.
- `PitchBendCurvesTest`: 9 passed, 0 failed; `SingToNotesWindowTest`: 13 PASS lines (11 slots + initTestCase + cleanupTestCase), 0 failed.
- `lmms render data/projects/demos/Ashore.mmpz -f wav` produced a 22377560 byte WAV.
- Not verified here (planner's real-run bar): the hold-out recordings, Surrender-Main truth match, GUI click-through, and the generated-tone measured numbers (67 vibrato points etc.) - the rules are implemented as written but those exact counts were not reproduced in a test.
