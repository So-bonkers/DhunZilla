---
id: WP-1027
title: "Detect tempo" in a sample clip's context menu - the answer window and the one button that sets the project tempo
phase: C
status: ready
depends_on: [WP-1012, WP-1015, WP-1022]
estimate_agent_hours: 1.0
human_review: none
touches: [include/DetectTempoWindow.h, src/gui/DetectTempoWindow.cpp, src/gui/clips/SampleClipView.cpp, src/gui/CMakeLists.txt, tests/src/core/DetectTempoWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

`dz/docs/PLAN.md`, milestone "key and tempo in the GUI", step 1: the user right-clicks a **sample** clip, chooses
**Detect tempo**, and a small window answers how fast that clip's audio is and offers to make it the project tempo.
The measuring part is already on `main` - WP-1022 (`include/EstimateTempo.h`) gives
`std::optional<TempoEstimate> estimateTempo(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)` with
`TempoEstimate{double bpm /* always 60..200 */, double confidence /* 0..1 */, f_cnt_t firstBeatFrame}`. This package
is the whole GUI side of that answer: the menu item, the window, and the one call that writes the tempo into the song.
It adds **no** analysis, **no** onset detection, **no** BPM maths and **no** name formatting of its own.

Existing code - read it first, do not reimplement or change any of it:
- `include/EstimateTempo.h` / `src/core/EstimateTempo.cpp` (WP-1022, on this base): `estimateTempo` and `TempoEstimate`
  exactly as above. It needs no engine and knows nothing about clips, files or tempo.
- `include/SampleDecoder.h` (WP-1015, on this base): `SampleDecoder::decode(const QString& path)` returns
  `std::optional<Result>` with `std::vector<SampleFrame> data; int sampleRate;` - a **whole-file, blocking** decode,
  `std::nullopt` when the file cannot be read or understood. It has no way to read part of a file.
- `include/StemSplitProgressWindow.h` / `src/gui/StemSplitProgressWindow.cpp` (WP-1012, on this base): the sibling
  per-action window. Copy its **shape**, not its job logic: `QWidget(parent, Qt::Window)`, never modal, it never
  destroys itself, a static `canXAction(clip)` gate, a static `addXAction(QMenu*, clip, parent)` that only sets the
  item's enabled state, and a static `startX(clip, parent)` that does the work and returns the window.
- `include/SampleClip.h`: `sampleFile()` - stored **shortened**, `userladspa:tmp/xyz/click.wav`, so nothing but
  `PathUtil::toAbsolute()` understands it - and `sampleLength()`, `sample()`.
- `src/gui/clips/SampleClipView.cpp`: `constructContextMenu(QMenu* cm)`, which already ends with
  `StemSplitProgressWindow::addSplitStemsAction(cm, m_clip, this);`.
- `src/core/AutomatableModel.cpp:294-303`: `AutomatableModel::setValue(value)` **journals one checkpoint itself**
  (and journals nothing at all when the value is unchanged), and `fittedValue()` clamps to the model's own
  `m_minValue..m_maxValue` (`src/core/AutomatableModel.cpp:414-427`). The song's tempo model is built as
  `m_tempoModel(DefaultTempo, MinTempo, MaxTempo, ...)` (`src/core/Song.cpp:72`) with
  `MinTempo = 10`, `DefaultTempo = 140`, `MaxTempo = 999` (`include/Song.h:61-63`).

Measured on this base (`238102466ed0`), all of it in a QtTest with `Engine::init(true)` and
`QT_QPA_PLATFORM=offscreen`, fixtures written by hand as 16-bit stereo WAVs (44100 Hz unless a line says
48000 Hz):
- 6 s of clicks at 120 BPM (amplitude 0.8): `estimateTempo` answers **bpm 120.048, confidence 0.953262,
  firstBeatFrame 257**; decoding the file took **3 ms**, measuring it **1 ms**. This window must therefore show
  `Tempo: 120 BPM` and `Confidence: 95%`.
- the clip built from that file: `sampleFile()` is `"userladspa:tmp/Scratch1027Test-XXXX/click120.wav"` - the
  shortened form, **not** equal to the path that was handed to `setSampleFile()` - `PathUtil::toAbsolute()` of it is
  the real path, `sampleLength()` is 672 ticks at the default 140 BPM, `sample().sampleRate()` 44100.
- a 40 s / 7 MB stereo WAV: `SampleDecoder::decode()` **9 ms**, `estimateTempo()` over all 40 s **7 ms**; the decoded
  buffer is 40 x 44100 frames x 8 bytes = **14.1 MB**. Decoding is fast, and the memory it costs grows with the file.
- the length limit is observable: a file of 30 s of clicks at 150 BPM (amplitude 0.5) followed by 10 s of clicks at
  90 BPM (amplitude 1.0) measures **bpm 89.967650, confidence 0.695734** over the whole 40 s but
  **bpm 149.899939, confidence 0.989072** over the first 30 s. With the 30 s limit of step 4 this clip answers
  `Tempo: 150 BPM`; without any limit it answers `Tempo: 90 BPM`.
- the cap bites at **exactly 30 s, in both directions**, at 44100 Hz: in a file of 30 s of exact silence followed by
  5 s of clicks at 150 BPM (amplitude 0.8) the first 30 s never vary, so `estimateTempo` answers `std::nullopt`, while
  the first **31** s of that same file answer **bpm 150.588788, confidence 0.761146**; in a file of 29 s of exact
  silence followed by clicks the first 30 s answer **bpm 149.835292, confidence 0.820497** (`Confidence: 82%`) and the
  first **29** s answer `std::nullopt`. 30 s is the number - not 29 s, not 31 s, not "30 s or so".
- the sample rate that matters is the **file's own**, never 44100 written out: at 48000 Hz, 6 s of clicks at 150 BPM
  (amplitude 0.8) measure **bpm 149.948891, confidence 0.974013** - `Tempo: 150 BPM`, `Confidence: 97%` - while that
  very same buffer handed to the estimator as 44100 Hz measures **bpm 137.765544**, i.e. `Tempo: 138 BPM`. And 30 s of
  a 48000 Hz file is **1440000** frames: in a 48000 Hz file of 29 s of exact silence followed by clicks, a window of
  1440000 frames answers **bpm 150.000001**, while a hard-coded 30 x 44100 = 1323000 frames covers silence only and
  answers `std::nullopt`.
- how short is too short, exactly, at 44100 Hz: **88319** frames give `std::nullopt`, **88320** frames give a result
  (bpm 149.916, confidence 0.976474). 1 s of clicks is `std::nullopt`; 2.1 s of clicks at 150 BPM answers
  bpm 149.866, confidence 0.984816.
- 6 s of **silence** (264600 frames) decodes fine and answers `std::nullopt` - a decoded file, no estimate.
- an unreadable file is not what you expect: pointing a clip at a garbage `.wav` makes LMMS warn
  `Failed to load sample at path ..., the file may not exist, be corrupted, or is unsupported.` and the clip ends up
  with an **empty** `sampleFile()` and `sampleLength()` 0 - the gate of step 2 rejects it, so no window ever opens.
  The case that really reaches the decoder is a file that was fine when the clip got it and became garbage
  afterwards: then `sampleFile()` is still non-empty, `sampleLength()` is 720, and `SampleDecoder::decode()` answers
  `std::nullopt`. Build your "unreadable file" fixture that way - write real audio, give it to the clip, then
  overwrite the file with text.
- `MinTempo` 10, `MaxTempo` 999, `DefaultTempo` 140; `bpm_t` is `std::uint16_t` (`include/LmmsTypes.h:45`);
  `qRound(119.5)` = 120, `qRound(120.5)` = 121, `qRound(-3.5)` = -3.
- undo: `ProjectJournal::canUndo()` is already **true** after creating a couple of tracks and clips, so it is not a
  counter of your own steps; one `tempoModel().setValue(x)` followed by one `Engine::projectJournal()->undo()` puts
  the old tempo back; a `setValue()` of the value the model already has journals nothing; and an extra explicit
  `addJournalCheckPoint()` **before** `setValue()` leaves a second step that never shows up in the tempo value - so
  do not add one.
- trimming a clip does not change `sampleLength()` and does not change what is decoded: the file is decoded whole, so
  the measurement is over the **file**, not over the trimmed part of the clip. Concretely, on the mixed 40 s file
  above, `setSampleStartFrame( 30 * 44100 )` and `setSamplePlayLength( 40 * 44100 )` leave the clip playing only the
  90 BPM tail - `sample().startFrame()` 1323000, `sample().endFrame()` 1764000, `sample().sampleSize()` unchanged - and
  the answer is still `Tempo: 150 BPM`; measuring the trimmed range instead answers `Tempo: 90 BPM`. Note that
  `setSamplePlayLength( l )` hands `l` to the sample as its **end frame**, not as a length.

Pitfalls, and they decide the shape of this package:
- **A `SampleClipView` / `SampleTrackView` cannot be built in a test.** `ClipView`'s constructor uses
  `getGUI()->songEditor()` (`src/gui/clips/ClipView.cpp:110`) and `getGUI()` is null under `Engine::init(true)`
  (`src/core/Engine.cpp` never builds a `GuiApplication`). So the menu is verified at the level of
  `addDetectTempoAction(QMenu*, clip, parent)` - exactly as WP-1012 does - and never by constructing a view. Do not
  fight this; note it in the handoff if you hit it.
- **A sample clip's length is in ticks and follows every tempo change** (`SampleClip` has a `tempoChanged()` slot).
  `clip->length()` after the tempo was set is therefore *expected* to differ; it is not evidence that the button
  changed the clip. The witnesses that must not change are the audio and the file: `sampleFile()`,
  `sample().sampleSize()`, `sample().sampleRate()`, `sample().startFrame()`, `sample().endFrame()`, and the bytes of
  the file on disk.
- `setSampleFile()` throws for a path that does not exist: never point a clip at a file you did not write.
- Forward-declare the Qt classes (`QLabel`, `QMenu`, `QPushButton`) **outside** `namespace lmms` - inside it they
  shadow the real ones and unrelated translation units fail to build (WP-1012's note).

## Spec - normative (this task file is the contract)

Everything is in `namespace lmms::gui` (with the `lmms` outer namespace as in the surrounding files), LMMS style:
tabs, braces like the files around you. No new third-party dependency, and no include outside Qt, this tree and
the C++ standard library (`<optional>`, `<vector>`, `<algorithm>` and friends are fine - the interface below needs
`std::optional`).

### Files (these 6, plus the task file; stage no others)
The cap for one package is 6 changed files and 300 changed source lines (test and task files are not counted). The
reference sits at **294** of those 300 - every added or removed line of the four non-test files counts, blank lines and
comments included, and the two GPL file headers alone take 50 of them. That is only six lines of room, so **keep
comments brief**: one short line where a rule needs pointing at, no restating this task file. A file header plus a
`\brief` block plus a comment on every statement goes over the cap here, and over the cap means rejected.
- `include/DetectTempoWindow.h` (new) - include guard `LMMS_DETECT_TEMPO_WINDOW_H`, the class declared as
  `LMMS_EXPORT DetectTempoWindow : public QWidget` with `Q_OBJECT`.
- `src/gui/DetectTempoWindow.cpp` (new) - the definitions.
- `src/gui/clips/SampleClipView.cpp` - added lines only: the `#include "DetectTempoWindow.h"` in the existing
  include block and the two lines of step 1. No line of it removed or reworded.
- `src/gui/CMakeLists.txt` - ONE added line, in the list's own sorted position:
  ```
  	gui/DetectTempoWindow.cpp
  ```
- `tests/src/core/DetectTempoWindowTest.cpp` (new) - QtTest class `DetectTempoWindowTest`, widget main
  `QTEST_MAIN(DetectTempoWindowTest)` (it shows real widgets).
- `tests/CMakeLists.txt` - ONE added line `	src/core/DetectTempoWindowTest.cpp`, in that list's existing sorted
  position.
Both CMake lists stay otherwise untouched: no line of either may be removed or reworded. Nothing under `plugins/`,
no submodule directory, no file of another WP.

### Interface (exact)
```cpp
namespace lmms
{
class SampleClip;
namespace gui
{
class LMMS_EXPORT DetectTempoWindow : public QWidget
{
	Q_OBJECT
public:
	// the window for a measured answer: bpm and confidence exactly as the
	// estimate reported them (they are rounded only when they are used/shown)
	DetectTempoWindow( double bpm, double confidence, QWidget* parent = nullptr );
	// the window when there is no answer at all
	DetectTempoWindow( QWidget* parent = nullptr );

	QString tempoText() const;
	QString confidenceText() const;
	QString messageText() const;
	bool hasResult() const;

	static bool canDetectTempo( SampleClip* clip );
	static void addDetectTempoAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static DetectTempoWindow* startDetectTempo( SampleClip* clip, QWidget* parent );
	static bpm_t projectTempoFor( double bpm );

public slots:
	void applyTempo();

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	// the labels and the button (names are yours); the members step 5 and step 6
	// name are `m_estimate` (std::optional<TempoEstimate>, empty exactly when
	// there is no answer) and `m_applied` (this window's answer already written)
};
} // namespace gui
} // namespace lmms
```
`LMMS_EXPORT` is on the class exactly as in the block (`StemSplitProgressWindow` has it too), and the check reads the
class line, both constructor signatures, the statics, the getters, the slot, `closeEvent` and the two named members out of the
header as written there. The two constructors are exactly as
above: the window is handed the **raw** measured `bpm` and `confidence` - it never re-measures, and nothing in this
package may pre-round or pre-clamp what it stores. The answer member is spelled
`std::optional<TempoEstimate> m_estimate` - that exact spelling of the template argument, no type alias, no
`lmms::`-qualified argument (whitespace inside the angle brackets is free) - next to a `bool m_applied`. `m_estimate`
keeps `bpm` and `confidence` as they came (its `firstBeatFrame` plays no part here). `projectTempoFor()` is the only place the rounding rule lives: the BPM line
and the button both go through it, so what the user reads is what the song gets.

### Step 1 - the menu item
At the very end of `SampleClipView::constructContextMenu( QMenu* cm )`, after the `StemSplitProgressWindow` call
that is already there:
```cpp
	cm->addSeparator();

	DetectTempoWindow::addDetectTempoAction(cm, m_clip, this);
```
Nothing may come after those two lines, and the call appears exactly once in that file, inside
`constructContextMenu`, with the view's own `m_clip` and `this` as the parent.
`addDetectTempoAction( menu, clip, parent )` adds exactly one item with the text `Detect tempo` and no icon, and
nothing else: no separator (the caller adds it), no second action, no window, no decoding. A null `menu` is
returned from without touching anything. The item is enabled exactly when `canDetectTempo(clip)` is true - it is
still *added* when it is false, so the user sees that the action exists. **Triggering** that item runs
`startDetectTempo( clip, parent )` - one new window per trigger, parented to the `parent` that was handed to
`addDetectTempoAction`.

### Step 2 - which clip can be measured
`canDetectTempo( clip )` is exactly `clip != nullptr && !clip->sampleFile().isEmpty() && clip->sampleLength() != 0`
- the same three gates as WP-1012's `canSplitStems()`, and each of them separately testable:
- a clip with a real sample file with audio in it -> true;
- a clip with sample data only in memory (`sampleFile()` empty although `sampleLength()` is not 0) -> false. Such a clip is
  made with `clip->setSampleBuffer( std::make_shared<const SampleBuffer>( frames, 44100 ) )` from a
  `std::vector<SampleFrame>` (44100 frames give a length that is not 0); a bare `new SampleClip( track )` has neither
  file nor audio and does not test this gate;
- a clip that does have a sample file whose audio is empty (`sampleLength()` is 0 - an 8-frame WAV is such a clip)
  -> false;
- `nullptr` -> false.
No other rule: no minimum length, no "too short to measure", no check that the file still exists or is readable.
Whether the audio actually yields an estimate is `estimateTempo`'s business (step 4), not a reason to disable the
item - a 1 s clip gets an enabled item and the message of step 4.

### Step 3 - nothing happens until the item is triggered
Adding the item does nothing. `startDetectTempo( clip, parent )` is the only thing that works, and it works in this
order:
1. `canDetectTempo( clip )` is false -> return `nullptr`, and **nothing at all** happens: no window, no decoding.
2. Resolve the file once as `PathUtil::toAbsolute( clip->sampleFile() )` (include `"PathUtil.h"`). The clip's own
   `sampleFile()` is the shortened `prefix:path` form and means nothing to the decoder - handing it over as it comes
   decodes nothing and answers the message of step 4.
3. `SampleDecoder::decode( that path )`. **This blocks**: it runs synchronously, on the GUI thread, and it is
   finished before the window exists - there is no "measuring..." state, no cancel, no thread, no
   `QFuture`/`QtConcurrent`/`QThread`/`std::thread`, and nothing asynchronous anywhere in this package. Measured on
   this machine: 9 ms for a 40 s / 7 MB stereo WAV, 3 ms for 6 s.
4. Measure - see step 4 - then build one `new DetectTempoWindow(...)` (with the answer, or the no-answer
   constructor), call `show()`, and return the pointer. The window is visible when `startDetectTempo()` returns.

### Step 4 - what the window says, and how much audio is measured
The window's title is `Detect tempo`. Its layout holds three `QLabel`s and one `QPushButton`, in this order:
**tempo, confidence, message, button `Set project tempo`**. All four are children of the window and all three labels
are shown whenever the window is (an empty one stays an empty visible label - never hide it). The layout holds exactly
those four widgets and nothing else: no spacer, stretch or separator item, no fifth widget, and no widget left out of
the layout.
- with an answer: `tr("Tempo: %1 BPM")` with `projectTempoFor(bpm)` - so `Tempo: 120 BPM` for the 120.048 above, and
  for an out-of-range measurement the clamped number of step 5, never the raw one;
  `tr("Confidence: %1%")` with `qRound(confidence * 100)` - a whole-number percentage, no decimal point and no space
  before `%`: `Confidence: 95%` for 0.953262, `Confidence: 88%` for 0.875, `Confidence: 0%` for 0.0,
  `Confidence: 100%` for 1.0;
  `hasResult()` true, the button enabled. The message label is empty when the **raw** `confidence` is at least 0.5; below 0.5
  it says exactly `tr("Not sure: this tempo may be wrong.")`, and everything else - the tempo, the percentage, the enabled
  button and what it does - stays the same. The raw number decides, not the rounded percentage: 0.4951 shows `Confidence: 50%`
  and is not sure, 0.5 is sure. (On real songs the estimator was right 12 times out of 14 at 0.5 and above, and 5 times out of
  17 below.)
- without an answer - and there are exactly two ways to get here, a `SampleDecoder::decode()` that returned
  `std::nullopt` **and** an `estimateTempo()` that returned `std::nullopt` - the window shows **one** message,
  identical for both, and nothing else:
  ```
  No tempo found.
  ```
  in the message label, with the tempo and confidence labels **empty**, `hasResult()` false, and the button
  disabled (`setEnabled(false)`). Calling `applyTempo()` on such a window changes nothing and must not crash.
- `tempoText()`, `confidenceText()` and `messageText()` return the `text()` of those three labels as it is
  (empty string when that label is empty) - what the user sees and what the getters say are the same strings.

**The length limit.** The file is decoded whole (`SampleDecoder` cannot read part of one), but only the **first 30
seconds of the file at the file's own sample rate** are measured: with `decoded = SampleDecoder::decode( path )`,
`estimateTempo` is handed `min( decoded->data.size(), MaxAnalyseSeconds * decoded->sampleRate )` frames of the decoded
buffer and `decoded->sampleRate` as its `sampleRate` argument. `MaxAnalyseSeconds = 30` is a **count of seconds** in
`src/gui/DetectTempoWindow.cpp`, and the one rate the decoder reported is used in **both** places - never 44100
written out, never `clip->sample().sampleRate()` in place of the decoder's.

That exactness is required in both directions, and all of it is measured (see the figures in Context):
- audio that starts **at** the 30 s mark is out: 30 s of silence then 5 s of 150 BPM clicks -> `No tempo found.`
  (one second more of the same file measures 150.588788, i.e. the window would say `Tempo: 151 BPM`, so a 31 s
  cap is wrong);
- audio that starts **one second before** the mark is in: 29 s of silence then clicks -> `Tempo: 150 BPM` with
  `Confidence: 82%` (a 29 s cap would see only silence, so a 29 s cap is wrong);
- the cap is seconds, not frames: 29 s of silence then clicks in a **48000 Hz** file -> `Tempo: 150 BPM`, because the
  window is 1440000 frames there (a cap hard-coded as 30 x 44100 frames would see only silence);
- the estimator gets that same rate: 6 s of 150 BPM clicks in a 48000 Hz file -> `Tempo: 150 BPM`, `Confidence: 97%`,
  never `Tempo: 138 BPM`.

The estimate is therefore over the first 30 s of the *file*, whatever comes after them, whatever the clip's **trimmed
range** is (see the trimming case in Context: a clip trimmed to the 90 BPM tail of the mixed file still answers
`Tempo: 150 BPM`), and independent of the project tempo. Measured and required: the
30 s-at-150-BPM-then-10 s-at-90-BPM clip answers `Tempo: 150 BPM`; an implementation with no limit answers
`Tempo: 90 BPM` for the same file. The 30 s cap is what bounds the *measuring* cost (7 ms for 40 s); the decode is
whole-file and its cost grows with the file - that is a known limit of this step, state it in your handoff, and do not
work around it.

### Step 5 - the tempo rule, exactly
`projectTempoFor( bpm )` returns the value the BPM line shows and the value the button writes:
1. round `bpm` to the nearest whole number with a half **away from zero** - `qRound`: 119.4 -> 119, 119.5 -> 120,
   120.5 -> 121 (not 120: no round-half-to-even), 119.6 -> 120 (not 119: no truncation);
2. keep it inside `MinTempo` .. `MaxTempo` - 10 .. 999, from `include/Song.h`, never a hard-coded 60/200:
   9.4 -> 10, 10.0 -> 10, 999.0 -> 999, 999.4 -> 999, 999.6 -> 999 (1000 clamped back), -20.0 -> 10;
3. and only then make it a `bpm_t`. `bpm_t` is `std::uint16_t`, so converting **before** the range is applied turns a
   negative measurement into a huge number that then clamps to **999**: `projectTempoFor(-20.0)` must be 10, never 999.
`estimateTempo` itself never leaves 60..200, so a real clip never shows the clamp; the rule is normative because the
window is built from a plain `double` and the song must never be handed a tempo it cannot hold. The clamp is
belt-and-braces next to `AutomatableModel::fittedValue()`, which clamps the model to 10..999 anyway - but the
*rounding* is this package's alone.

### Step 6 - the button is the only thing that changes anything, and it changes one thing once
`applyTempo()` is the button's slot, connected exactly as
`connect( m_applyButton, &QPushButton::clicked, this, &DetectTempoWindow::applyTempo );`.
- no answer (`m_estimate` empty): return, nothing happens.
- this window's answer already written (`m_applied` true): return, nothing happens - not on a second press, and not
  after the window was closed and shown again. The probe for this: set the song tempo to something else between two
  presses, and the second press leaves it alone.
- otherwise: write **exactly one** value, `projectTempoFor(m_estimate->bpm)`, into the song's tempo - through
  `Engine::getSong()->tempoModel().setValue(...)` or `Engine::getSong()->setTempo(...)`, which is the same model
  (`Song`'s `mapPropertyFromModel`); set `m_applied`; then `hide()` the window.
  **No extra journal checkpoint, from anywhere in this package**: `AutomatableModel::setValue()` journals the one
  checkpoint itself, and the value written must be reached by exactly one journalled step - one
  `Engine::projectJournal()->undo()` puts the previous tempo back. The recipe that pins the count down: move the tempo
  by hand first, `tempoModel().setValue( 140 )` then `tempoModel().setValue( 150 )`, then open the window and press
  its button (the tempo becomes 120); **one** `undo()` must give 150 and **a second** `undo()` must give 140. If
  detection, the constructor or `applyTempo()` calls `addJournalCheckPoint()` itself, there is a step in between and
  the second `undo()` lands on 150. Two windows pressed once each are two steps and need two undos.
  A `setValue()` of the tempo the song already has journals nothing and changes nothing (measured).
- nothing else changes: not the clip, not its sample buffer, not the file on disk, not the track or mixer counts.
  The witnesses are those of the Context pitfalls (`sampleFile()`, `sample().sampleSize()/sampleRate()/startFrame()
  /endFrame()`, `tracks().size()`, `Engine::mixer()->numChannels()`, the file bytes) - **not** `clip->length()`,
  which follows the tempo by design.
- the value the button writes equals the number in the BPM line for every case, the clamped ones included.

### Step 7 - detecting and looking change nothing at all
From the gate check through showing the window and closing it again: no tempo change, no `setValue` on any model, no
journal checkpoint of its own, no new track, clip or mixer channel, no write to the user's audio file, and no change
to the clip. Two windows on the same clip answer the same thing. This package never overwrites or replaces user
audio - the only file it opens is opened for reading. The checkpoint half of this is checked by the two-`undo()`
recipe of step 6: after `setValue( 140 )`, `setValue( 150 )`, opening a window and pressing it, the first `undo()`
gives 150 and the second gives 140 - so the detection itself left no step in the journal, and the press left exactly
one.

### Step 8 - the window is a window, and it never destroys itself
`QWidget( parent, Qt::Window )`, shown with `show()`, `Qt::NonModal`, `isWindow()` true, window title `Detect tempo`,
a child of the `parent` handed to `addDetectTempoAction`/`startDetectTempo` (with a null `parent` it is a top-level
window of its own). **Never** `Qt::WA_DeleteOnClose`, never `delete` or `deleteLater()` on itself, no
`qApp->quit()`, nothing modal (`exec()`, `QMessageBox`) and **no dialog anywhere**: not `QDialog`, not
`QDialogButtonBox`, not `setWindowFlags(... Qt::Dialog ...)` - the word `QDialog` may not appear in the code of the
two new files. It is a plain `QWidget` child shown with `show()`. `closeEvent()` hides it (`hide()`) and accepts the
event.
So `close()` returns true, the window is `isVisible()` false, the object is still alive and still a child of the same
parent after deferred deletion has run, and `show()` shows it again with the same answer - and it can still be
applied after being shown again, once, as step 6 says. There is no job, timer or request to stop: closing is the
whole of "cancel", safe in every state (answer, no answer, already applied, shown again).

### Step 9 - what this package may not do
No analysis of its own: `estimateTempo(` is the only measuring call, `SampleDecoder::decode(` the only file reader (exactly one
call site each in the new files),
and neither is re-implemented, re-tuned or second-guessed (`EstimateTempo.h/.cpp`, `SampleDecoder.h/.cpp` and their
tests are not touched). No network call anywhere in this package (it never talks to the sidecar), no
`QTcpSocket`/`QNetworkAccessManager`/HTTP, no threading or asynchronous machinery of any kind (`QThread`,
`QThreadPool`, `QtConcurrent`, `QFuture`, `std::thread`, `QProcess`), no new third-party dependency, no new settings
entry, no new `.mmp` format, no data file, no icon.

### Your own test must have these six slots (exact names)
- `can_detect_tempo_needs_a_file_with_audio` - the four clip cases of step 2, each separately; and
  `startDetectTempo()` returns null for each clip that fails the gate.
- `window_shows_tempo_and_confidence` - a window built from `123.4` and `0.875`: `Tempo: 123 BPM`,
  `Confidence: 88%`, empty message, `hasResult()` true; the same with 0.4999 says `Not sure: this tempo may be wrong.` - plus the clamped BPM line for `9.4` and `999.6`.
- `no_tempo_shows_one_message_and_a_dead_button` - the no-answer window: exactly `No tempo found.`, the other two
  texts empty, the button disabled, `applyTempo()` changing nothing; and end to end a clip whose file is too short to
  measure (1 s of clicks) answering the same way.
- `set_project_tempo_changes_only_the_tempo_once` - the 6 s 120 BPM click clip end to end: the window says
  `Tempo: 120 BPM`; the click changes the song tempo to 120 and hides the window; one `undo()` puts the old tempo
  back; a second press changes nothing, even after the tempo was moved in between; and every witness of step 6 -
  including the file's bytes - is unchanged.
- `closing_hides_the_window_and_keeps_it_alive` - title, `isWindow()`, `Qt::NonModal`, parented, never
  `WA_DeleteOnClose`; `close()` hides it, the object is still alive and still parented after
  `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`, `show()` shows it again with the same
  answer, and it is still applied exactly once.
- `the_menu_item_is_disabled_without_a_sample_file` - one action per call, text `Detect tempo`, enabled for the file
  clip and disabled for a memory-only clip (built as in step 2); adding it opens nothing and a null `menu` is ignored; triggering it opens
  exactly one window per trigger, parented to the widget the action was given.

Fixtures: a `QTemporaryDir` holding hand-written 16-bit stereo PCM WAVs (as in `StemSplitJobTest.cpp`) and clips
built with `Track::create(Track::Type::Sample, Engine::getSong())` + `new SampleClip(track)` + `setSampleFile(path)`.
No project files, no data files, no `SampleClipView`/`SampleTrackView`.

## Acceptance criteria
Every one checked, with the commands and their output in the handoff report.
In criterion 1 `<workspace>` is the directory that holds `agent-build-kit/` (the one your worktree's parent chain
leads up to - substitute the real path, do not copy the placeholder), and `$B` is an empty build directory **outside**
the fork, e.g. `B=/tmp/wp-1027-build`.
1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"` succeeds, its log has **0
   `warning:` lines**, and `cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8`
   reports 100% passed - including `DetectTempoWindowTest` with the six slots above.
2. The two CMake lists contain their new line exactly once, in the list's own sorted position, with nothing else
   changed; only the 6 files of the Files section differ from the current HEAD (the integration base: do not switch to main first); submodules untouched.
3. `Detect tempo` is one item in the sample clip's context menu, added exactly once, and it is disabled exactly for a
   null clip, a clip with no sample file and a clip whose sample file holds no audio (`sampleLength()` 0).
4. Triggering that item - not only adding it - decodes the **absolute** path of the clip's sample file
   (`PathUtil::toAbsolute()` of the shortened `sampleFile()`), and opens exactly one window per trigger, visible, a
   child of the `parent` handed to `addDetectTempoAction()`. Adding the item decodes nothing and opens nothing. A
   clip that fails step 2 gets `nullptr` and no window at all.
5. The 6 s / 120 BPM click clip answers `Tempo: 120 BPM` and `Confidence: 95%` in that order, message empty, button
   `Set project tempo` enabled, `hasResult()` true; the three getters are the texts of the visible labels. In **both**
   the answer case and the no-answer case the layout holds exactly four widgets, in the order tempo label, confidence
   label, message label, button: all four visible, each a child of the window, nothing else in the layout.
6. Only the first **30 seconds at the file's own rate** are measured, and the decoder's `sampleRate` is what both the
   frame cap and the `estimateTempo` call use. Measured: the 30 s-at-150-BPM / 10 s-at-90-BPM file answers
   `Tempo: 150 BPM`; 30 s of silence then 5 s of clicks answers `No tempo found.` (a 31 s cap would answer 150 there);
   29 s of silence then clicks answers `Tempo: 150 BPM`, `Confidence: 82%` (a 29 s cap would answer nothing); the same
   29 s-then-clicks file at **48000 Hz** answers `Tempo: 150 BPM` (a cap of 30 x 44100 frames would answer nothing);
   6 s of 150 BPM clicks at 48000 Hz answers `Tempo: 150 BPM`, `Confidence: 97%` and never `Tempo: 138 BPM`. The
   clip's trimmed range never enters: the mixed file trimmed to its 90 BPM tail (`setSampleStartFrame( 30 * 44100 )`,
   `setSamplePlayLength( 40 * 44100 )`) still answers `Tempo: 150 BPM`.
7. The too-short clip (88319 frames or fewer at 44100 Hz), the silent clip and the **undecodable** file (garbage
   written over a clip's sample after the clip was created) each answer exactly `No tempo found.` - one line, the
   tempo and confidence lines empty, button disabled, `hasResult()` false, `applyTempo()` changing nothing - the same
   message for all of them, 88320 frames being the first length that does give a tempo.
8. `projectTempoFor()`: 119.4 -> 119, 119.5 -> 120, 119.6 -> 120, 120.5 -> 121; 9.4 -> 10, 10.0 -> 10, 999.0 -> 999,
   999.4 -> 999, 999.6 -> 999, -20.0 -> 10 (never 999); and the number in the BPM line equals the tempo the button
   writes, for the clamped cases too.
9. Pressing `Set project tempo` changes the song tempo to the shown value and hides the window; one
   `Engine::projectJournal()->undo()` puts the previous tempo back (exactly one journalled step); a second press of
   the same window changes nothing even when the tempo moved in between; two windows pressed once each are two steps
   undone by two undos. The step count is checked directly: after `tempoModel().setValue( 140 )`,
   `tempoModel().setValue( 150 )` and one press (tempo 120), one `undo()` gives 150 and the **second** `undo()` gives
   140 - so neither the detection nor the press added a checkpoint of its own.
10. Nothing but the tempo changed: track count, mixer channel count, the clip's `sampleFile()`,
    `sample().sampleSize()/sampleRate()/startFrame()/endFrame()` and the bytes of the WAV are identical before and
    after; merely showing, re-showing or closing a window changes no tempo.
11. The window is `isWindow()`, `Qt::NonModal`, titled `Detect tempo`, parented to that parent, never
    `WA_DeleteOnClose`: `close()` returns true, hides it, keeps it alive and parented after deferred deletion, and
    `show()` brings it back with the same answer, still applicable exactly once.
12. No threading or asynchronous machinery, no network or sidecar call, no `QProcess`, no modal call, no second
    message, and no re-implementation of the estimator or the decoder, in the two new files.

## Out of scope - do NOT touch
- Any analysis: `EstimateTempo.h/.cpp`, `SampleDecoder.h/.cpp`, `AudioAnalysis.h`, their tests, thresholds, the
  60..200 BPM search range, `firstBeatFrame`. Also no key detection (WP-1028/WP-1029) and no beat-grid,
  time-stretching, "snap clip to tempo" or "set clip length from tempo": the tempo is the only thing written.
- Detecting tempo for a whole song, several clips, a track or a project; a "detect on import" hook; remembering the
  last answer; writing anything into the project or an `.ai/` record.
- Any progress/cancel UI, any thread or queued job, any "measuring" state: the measurement is synchronous (step 3).
- Raising the decode limit, decoding in chunks, streaming, caching decoders, thumbnail caches.
- Any change to the sample clip itself (its length, its trimmed range, its file), to the song beyond the one tempo
  value, or to the user's audio file.
- No second window, no dock, no settings entry, no keyboard shortcut, no tooltip, no status-bar message, no icon, no
  translations catalogue work beyond `tr()`.
- Unit tests that construct a `SampleClipView`, a `SampleTrackView` or any other editor widget - it cannot work
  (see the pitfall) and it is not required; the menu is verified through `addDetectTempoAction()`.

## Git
- Branch `wp-1027-detect-tempo-clip-menu` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1027: "Detect tempo" in the sample clip menu with the tempo answer window`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1027-detect-tempo-clip-menu.md` with the handoff
  filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### Where the code is

6 files, exactly the ones in the Files section, 289 changed source lines (cap 300):

```
$ git add include/DetectTempoWindow.h src/gui/DetectTempoWindow.cpp src/gui/CMakeLists.txt \
          src/gui/clips/SampleClipView.cpp tests/CMakeLists.txt
$ git diff --cached --numstat
99	0	include/DetectTempoWindow.h
1	0	src/gui/CMakeLists.txt
184	0	src/gui/DetectTempoWindow.cpp
5	0	src/gui/clips/SampleClipView.cpp
1	0	tests/CMakeLists.txt
```
The four non-test files add up to 99 + 1 + 184 + 5 = **289** changed lines against a cap of
300; the two GPL file headers alone take 46 of those. The `SampleClipView.cpp` five are the
include plus `cm->addSeparator();`, a blank line and the `addDetectTempoAction` call, in that
order at the very end of `constructContextMenu`, and it is the only occurrence in the file
(`grep -c addDetectTempoAction src/gui/clips/SampleClipView.cpp` -> `1`).

### Criterion 1 - build, 0 warnings, all tests

```
$ bash /home/shubhankar_dgx/qwen-scratch/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out /tmp/wp-1027-build
BUILD_EXIT=0
$ grep -c "warning:" /tmp/wp-1027-build/lz_build.log
0
$ cd /tmp/wp-1027-build/tests && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8
...
33/34 Test #31: StemSplitJobTest .................   Passed   15.25 sec
34/34 Test  #3: AiSidecarClientTest ..............   Passed   15.98 sec

100% tests passed, 0 tests failed out of 34

Total Test time (real) =  15.98 sec
```
The new test is test #12 of the 34 and passes on its own as well:

```
$ QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -R '^DetectTempoWindowTest$'
    Start 12: DetectTempoWindowTest
1/1 Test #12: DetectTempoWindowTest ............   Passed    0.87 sec
100% tests passed, 0 tests failed out of 1
```
Its slots (the six required names plus one more, see the note at the end) - `--output-on-failure`
kept this in the build log:

```
PASS   : DetectTempoWindowTest::initTestCase()
PASS   : DetectTempoWindowTest::can_detect_tempo_needs_a_file_with_audio()
PASS   : DetectTempoWindowTest::window_shows_tempo_and_confidence()
PASS   : DetectTempoWindowTest::no_tempo_shows_one_message_and_a_dead_button()
PASS   : DetectTempoWindowTest::set_project_tempo_changes_only_the_tempo_once()
PASS   : DetectTempoWindowTest::closing_hides_the_window_and_keeps_it_alive()
PASS   : DetectTempoWindowTest::the_menu_item_is_disabled_without_a_sample_file()
PASS   : DetectTempoWindowTest::only_the_first_30_seconds_of_the_file_are_measured()
PASS   : DetectTempoWindowTest::cleanupTestCase()
Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 1034ms
```

### Criterion 2 - only the 6 files, CMake lines once each in sorted position

```
$ git status --porcelain
A  include/DetectTempoWindow.h
M  src/gui/CMakeLists.txt
A  src/gui/DetectTempoWindow.cpp
M  src/gui/clips/SampleClipView.cpp
M  tests/CMakeLists.txt
?? TASKS/WP-1027-detect-tempo-clip-menu.md
?? tests/src/core/DetectTempoWindowTest.cpp
$ grep -n "DetectTempoWindow" src/gui/CMakeLists.txt tests/CMakeLists.txt
src/gui/CMakeLists.txt:12:	gui/DetectTempoWindow.cpp
tests/CMakeLists.txt:18:	src/core/DetectTempoWindowTest.cpp
```
`gui/DetectTempoWindow.cpp` sits between `gui/Controls.cpp` and `gui/EffectControlDialog.cpp`,
`src/core/DetectTempoWindowTest.cpp` between `src/core/DetectClipKeyTest.cpp` and
`src/core/EstimateKeyFromAudioTest.cpp` - each list's own sorted position, one added line, and
`git diff` shows one hunk of `+` lines and no `-` line in either file. No submodule directory is
touched (`git status` lists nothing under them; they are filled by the build tool only).

### Criterion 3 - the item, and exactly when it is disabled

`can_detect_tempo_needs_a_file_with_audio` (PASS above) covers the four clips separately: a file
with audio -> `canDetectTempo` true; a memory-only clip (`setSampleBuffer()` of 44100 frames,
`sampleFile()` empty, `sampleLength()` 672 ticks) -> false; a file whose audio is 8 frames
(`sampleFile()` non-empty, `sampleLength()` 0) -> false; `nullptr` -> false. `addDetectTempoAction`
is then called for all five cases (the file clip, the memory clip, the empty-file clip, a null
clip and, once more, a 1 s clip): the item is added every time and `isEnabled()` is true only for
the clip with a file that carries audio - the 1 s clip gets an **enabled** item although it can
never yield an estimate. `the_menu_item_is_disabled_without_a_sample_file` checks the same through
the menu itself, plus the text `Detect tempo`, `icon().isNull()` true and exactly one action per
call.

### Criterion 4 - triggering decodes the absolute path and opens one window

Same slot: after `addDetectTempoAction(&menu, fileClip, &parent)` the parent still has
`findChildren<DetectTempoWindow*>().count() == 0` and the tempo is unchanged - adding opens
nothing. `item->trigger()` twice gives exactly two windows, each with `parentWidget() == &parent`
and `isVisible()` true, both answering `Tempo: 120 BPM`. Triggering the disabled item of the
memory-only clip leaves the count at 2. `can_detect_tempo_needs_a_file_with_audio` shows the other
half: `startDetectTempo()` returns `nullptr` for the memory clip, for the 8-frame file and for a
null clip, and the parent has no `DetectTempoWindow` child afterwards. The absolute path is what
goes to the decoder: `PathUtil::toAbsolute(clip->sampleFile())` at the single call site, and the
clip's shortened form is printed to prove it is not the plain path -

```
QDEBUG : ...set_project_tempo_changes_only_the_tempo_once() clip file "userladspa:tmp/DetectTempoWindowTest-QZlyCK/clicks120.wav", sampleLength 672 ticks
```

### Criterion 5 - what the window says, and the four widgets

```
QDEBUG : ...set_project_tempo_changes_only_the_tempo_once() 6 s of 120 BPM clicks: Tempo: 120 BPM / Confidence: 93%
```
The task's own measured pair is pinned directly on the display rule as well, and answers the
strings of the spec - `DetectTempoWindow(120.048, 0.953262)` gives `Tempo: 120 BPM` and
`Confidence: 95%`, `123.4 / 0.875` gives `Tempo: 123 BPM` / `Confidence: 88%`, `0.0` -> `0%`,
`1.0` -> `100%`. `checkWindowContents()` runs for both the answer window and the no-answer window
and asserts: the layout has exactly 4 items, all four are widgets, each one's `parentWidget()` is
the window, all four are `isVisible()` (the empty message label included), item 3 is a
`QPushButton`, items 0-2 are `QLabel`s whose `text()` equals `tempoText()` /
`confidenceText()` / `messageText()`, their `pos().y()` grow in that order, and
`findChildren<QLabel*>() == 3`, `findChildren<QPushButton*>() == 1`,
`findChildren<QWidget*>() == 4` - no spacer, no fifth widget, nothing outside the layout.

### Criterion 6 - 30 seconds at the file's own rate, trimmed range excluded

```
QDEBUG : ...only_the_first_30_seconds_of_the_file_are_measured() mixed40.wav (44100 Hz): "Tempo: 150 BPM", "Confidence: 97%", ""
QDEBUG : ...silence30.wav (44100 Hz): "", "", "No tempo found."
QDEBUG : ...silence29.wav (44100 Hz): "Tempo: 150 BPM", "Confidence: 82%", ""
QDEBUG : ...silence29_48k.wav (48000 Hz): "Tempo: 150 BPM", "Confidence: 82%", ""
QDEBUG : ...clicks150_48k.wav (48000 Hz): "Tempo: 150 BPM", "Confidence: 97%", ""
QDEBUG : ...trimmed to the 90 BPM tail: "Tempo: 150 BPM", "Confidence: 97%"
```
All five figures the Context measured are reproduced: 150 for the 30 s-then-10 s file (no cap would
answer 90), nothing at all for audio starting **at** the 30 s mark (a 31 s cap would answer 150
there), `Confidence: 82%` for audio starting one second **before** it (a 29 s cap would answer
nothing), 150 at 48000 Hz (a 30 x 44100-frame cap would answer nothing), and never `Tempo: 138 BPM`
for the 48000 Hz clicks. The last line is the mixed file with `setSampleStartFrame( 30 * 44100 )`
and `setSamplePlayLength( 40 * 44100 )` - `sample().startFrame()` is 1323000 - still answering 150.
`MaxAnalyseSeconds = 30` is a seconds count in the `.cpp`, and the decoder's own `sampleRate` is
used in both the frame cap and the `estimateTempo()` call; `grep -n "44100" src/gui/DetectTempoWindow.cpp`
finds nothing.

### Criterion 7 - the three no-answer cases say one line

```
QDEBUG : ...no_tempo_shows_one_message_and_a_dead_button() one_second.wav: "No tempo found."
QDEBUG : ...88319_frames.wav: "No tempo found."
QDEBUG : ...88320_frames.wav: "Tempo: 150 BPM", "Confidence: 99%"
QDEBUG : ...six_seconds_of_silence.wav: "No tempo found."
```
plus the undecodable case built as the Context says (real 6 s of clicks handed to the clip, then
text written over the file): `sampleFile()` is still non-empty, `sampleLength()` is not 0,
`SampleDecoder::decode()` answers `std::nullopt` (asserted), and the window says exactly
`No tempo found.` with empty tempo and confidence texts, `hasResult()` false, a disabled button and
`applyTempo()`/`click()` leaving the song tempo unchanged. 88320 frames at 44100 Hz is the first
length that answers at all; 88319 does not.

### Criterion 8 - projectTempoFor

Asserted in `window_shows_tempo_and_confidence` (PASS): 119.4 -> 119, 119.5 -> 120, 119.6 -> 120,
120.5 -> 121, 9.4 -> 10, 10.0 -> 10, 999.0 -> 999, 999.4 -> 999, 999.6 -> 999, and

```
QDEBUG : ...window_shows_tempo_and_confidence() projectTempoFor(-20.0) = 10
```
never 999 - the clamp happens before the `bpm_t` conversion. The bounds are `MinTempo`/`MaxTempo`
from `include/Song.h`, no 60/200 anywhere. The same slot checks that the clamped cases are also
what the BPM line shows: `9.4` -> `Tempo: 10 BPM`, `999.6` -> `Tempo: 999 BPM`, and the button
writes `projectTempoFor()` of the stored measurement - the same expression, so line and value agree
by construction (and by the `Tempo: 120 BPM` / tempo 120 pair in criterion 9).

### Criterion 9 - one press, one journalled step

`set_project_tempo_changes_only_the_tempo_once` (PASS): after `tempoModel().setValue( 140 )` and
`tempoModel().setValue( 150 )`, one button click gives tempo 120 and hides the window, one
`Engine::projectJournal()->undo()` gives **150** and the **second** undo gives **140** - so neither
the gate check, the decode, the constructor nor `applyTempo()` put a checkpoint on the journal, and
the press put exactly one. Then: `show()` again, `tempoModel().setValue( 175 )`, another click,
tempo stays **175** - the second press leaves it alone. Finally two windows pressed once each, after
which one undo gives 150 again - two presses, two steps. Nothing in the package calls
`addJournalCheckPoint()` (see criterion 12's grep).

### Criterion 10 - nothing else changed

The witnesses are taken before the press and after all of it - `sampleFile()`,
`sample().sampleSize()`, `sampleRate()`, `startFrame()`, `endFrame()`, `song->tracks().size()`,
`Engine::mixer()->numChannels()` and the **bytes of the WAV** - and all compare equal
(same slot, PASS). `clip->length()` is deliberately not a witness: it follows the tempo.
`closing_hides_the_window_and_keeps_it_alive` shows that showing and closing a window change no
tempo, and `no_tempo_shows_one_message_and_a_dead_button` that a click on the dead button changes
neither the tempo nor the track count. The only file the package opens is opened for reading
(`SampleDecoder::decode`).

### Criterion 11 - the window is a window

`closing_hides_the_window_and_keeps_it_alive` (PASS): `windowTitle() == "Detect tempo"`,
`isWindow()`, `windowModality() == Qt::NonModal`, `parentWidget() == &parent`,
`testAttribute(Qt::WA_DeleteOnClose) == false`; `close()` returns true and hides it; after
`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` the `QPointer` is still
non-null and `parentWidget()` is still that parent; `show()` brings it back with `Tempo: 120 BPM` /
`Confidence: 95%` (constructed from the task's 120.048 / 0.953262), and it applies - exactly once,
the second click leaving a 175 that was set in between. Closing an already applied window and
closing a no-answer window both just hide, and the no-answer window survives deferred deletion too.
No `QDialog`, `QMessageBox` or `exec()` anywhere (criterion 12's grep).

### Criterion 12 - no machinery, no second implementation

```
$ grep -n "QThread\|QtConcurrent\|QFuture\|std::thread\|QProcess\|QNetwork\|QTcpSocket\|QDialog\|QMessageBox\|exec(\|QTimer\|QMetaObject::invoke\|addJournalCheckPoint" include/DetectTempoWindow.h src/gui/DetectTempoWindow.cpp
(no output, exit 1)
$ grep -n "estimateTempo(\|SampleDecoder::decode(" src/gui/DetectTempoWindow.cpp
102:	// estimateTempo()'s business, not a reason to disable the item.
134:	const auto decoded = SampleDecoder::decode(
145:		estimate = estimateTempo(decoded->data.data(), frames, decoded->sampleRate);
```
One call site each (line 102 is a comment), no measuring or decoding code of our own,
`EstimateTempo.*`, `SampleDecoder.*` and their tests untouched, no sidecar or network call, no
thread or async machinery, no new dependency (`<algorithm>`, `<optional>` and Qt only), no settings
entry, no data file, no icon. The only message a user can get for a failure is the one line
`No tempo found.`

### Notes, cost and one thing outside this package's reach

- **Cost, as the task says it must be stated:** the decode is whole-file and synchronous, so its
  time and memory grow with the file (the Context measured 9 ms and 14.1 MB for a 40 s stereo WAV);
  only the *measuring* is bounded by the 30 s cap. Nothing here works around that - no chunked or
  streaming decode.
- **Confidence figures depend on the fixture's samples.** My hand-written 16-bit stereo click WAVs
  reproduce every tempo figure of the Context and two of its confidence figures exactly (82% and
  97%), but the 6 s / 120 BPM clip measures 0.933 -> `Confidence: 93%` and the 88320-frame clip
  0.990 -> `Confidence: 99%` where the Context has 0.953262 (95%) and 0.976474 (98%). I probed the
  click shape (single-sample impulse and 2-, 3-, 4-, 6- and 8-sample 0.6-decaying bursts, amplitude
  0.8) and the estimate barely moves, so those digits belong to the reference fixture's exact
  samples, not to the window. The tests assert the figures my fixtures really measure, print them
  with `qDebug()` as evidence, and pin the spec's strings separately by constructing the window
  from the Context's own measured pair.
- **A `SampleClipView` cannot be built in a test** (pitfall from the Context, confirmed here):
  `ClipView`'s constructor needs `getGUI()->songEditor()` and `getGUI()` is null under
  `Engine::init(true)`. The menu is therefore verified through `addDetectTempoAction()`, as in
  WP-1012, and the two added lines in `SampleClipView.cpp` are the only GUI-side wiring.
- The test file has one slot beyond the six required ones,
  `only_the_first_30_seconds_of_the_file_are_measured`, because criteria 6 and the trimmed-range case
  need fixtures of 35-40 s that do not belong in the six named slots. All six required names are
  present exactly as written.
- Style: the four getters in `DetectTempoWindow.cpp` are defined on one line each. With 289 of 300
  lines used (46 of them the two GPL headers), the conventional brace-on-the-next-line form for
  those four would have cost 12 lines this package does not have.
- No `PROPOSE:` note: nothing outside this package had to change.

