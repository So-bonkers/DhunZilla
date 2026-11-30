---
id: WP-1029
title: "Detect key" on a MIDI clip - the answer window and marking that key in the piano roll
phase: C
status: ready
depends_on: [WP-1028]
estimate_agent_hours: 1.0
human_review: none
touches: [include/MidiClipView.h, src/gui/clips/MidiClipView.cpp, include/PianoRoll.h, src/gui/editors/PianoRoll.cpp, tests/src/core/DetectKeyWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

`dz/docs/PLAN.md`, milestone "key and tempo in the GUI", step 3: the user right-clicks a MIDI clip, chooses
**Detect key**, and a small window answers what key that clip is in and offers to put that key into the piano roll.
The answering part already exists on `main` - WP-1028 (`include/DetectClipKey.h`) gives
`std::optional<KeyEstimate> detectClipKey(const MidiClip*)` (tonic, mode, score, runner-up and its score) and
`QString keyDisplayName(const KeyEstimate&)` (`A minor`). This package is the whole GUI side of that answer: the
menu item, the window, and the one call that moves the piano roll's *existing* key and scale selectors onto the
answer. It adds **no** analysis, **no** name formatting and **no** highlighting of its own.

Existing code - read it first, do not reimplement or change any of it:
- `include/DetectClipKey.h` (WP-1028): `detectClipKey`, `keyedNotesForClip`, `keyDisplayName`. `keyDisplayName` is
  the only way this package may spell a key; it is untranslated by design (`A minor`, sharps for black keys).
- `include/EstimateKey.h` (WP-1020): `KeyEstimate{tonic, mode, score, runnerUpTonic, runnerUpMode, runnerUpScore}`
  and `KeyMode{Major, Minor}`. `tonic` is a pitch class `0..11` with C in class 0.
- `include/PianoRoll.h` / `src/gui/editors/PianoRoll.cpp`: the piano roll's own key and scale selectors are the
  private models `m_keyModel` and `m_scaleModel` (lines 380-381). Its constructor fills them (lines 379-403): the
  key list is `tr("No key")` followed by the twelve `s_noteStrings` (`src/gui/editors/PianoRoll.cpp:132`), and the
  scale list is `tr("No scale")` followed by every `ChordTable::getInstance().chords()` entry with `isScale()`,
  named by `chord.getName()`. Both models are connected to `PianoRoll::keyChanged()` (lines 386 and 403), which is
  `markSemiTone(SemiToneMarkerAction::MarkCurrentScale, false)` (line 4970) - that is the highlighting, and it
  already works.
- `src/gui/clips/MidiClipView.cpp`: `constructContextMenu(QMenu * _cm)` (line 199) is where a MIDI clip's
  right-click menu is built; it already disables an item for a clip without notes the same way
  (`if( m_clip->empty() ) { b->setEnabled( false ); }`, line 209).
- `include/ComboBoxModel.h`: `addItem`, `itemText(int)`, `currentText()`, `size()`, `findText(const QString&)` and
  the `IntModel` value it carries (`value()` / `setValue(int)`, clamped to the list range, `dataChanged()` only on a
  real change).
- The lifetime rules this window follows - the same ones as `StemSplitProgressWindow` in WP-1012, which is an
  accepted sibling package and is **not on this base**, so there is no such file here; the rules are stated here in
  full and nothing in this package may depend on reading that package. A per-action window in this fork is: a
  `QWidget( parent, Qt::Window )`, shown with `show()`, never `Qt::WA_DeleteOnClose`, never deleting itself - so
  `close()` only hides it and it can be shown again - and its menu item added by a static `addXAction( QMenu*, ... )`
  that sets the item's enabled state.

Measured on this base (`9852dca9c56b`), all of it in a QtTest with `Engine::init(true)` and
`QT_QPA_PLATFORM=offscreen`:
- key list: 13 entries - `No key` at 0, then `C`(1), `C♯ / D♭`(2), `D`(3), `D♯ / E♭`(4), `E`(5), `F`(6),
  `F♯ / G♭`(7), `G`(8), `G♯ / A♭`(9), `A`(10), `A♯ / B♭`(11), `B`(12). So a pitch class `p` is entry **`p + 1`**.
- scale list: 23 entries - `No scale`(0), `Major`(1), `Harmonic minor`(2), `Melodic minor`(3), `Diminished`(4),
  `Major bebop`(5), `Dominant bebop`(6), `Arabic`(7), `Enigmatic`(8), `Neopolitan`(9), `Neopolitan minor`(10),
  `Hungarian minor`(11), `Dorian`(12), `Phrygian`(13), `Lydian`(14), `Mixolydian`(15), `Aeolian`(16),
  `Locrian`(17), **`Minor`(18)**, `Chromatic`(19), `Half-Whole Diminished`(20), `Phrygian dominant`(21),
  `Persian`(22). `ComboBoxModel::findText` is an exact, case-sensitive match: `findText("Minor")` is 18,
  `findText("minor")` is -1 (the *chord* called `minor` is not in this list).
- the clip holding an A-C-E triad (keys 69, 72, 76, each 192 ticks) answers tonic 9 `KeyMode::Minor`
  `+0.888553105`, runner-up tonic 9 `KeyMode::Major` `+0.777647146` - `keyDisplayName` gives `A minor`, and three
  decimals of the two scores are `0.889` and `0.778`.
- `MidiClip::empty()` (`src/tracks/MidiClip.cpp`) is **"no note has a length other than 0"**, not "no notes": a clip
  with no notes is empty, a clip whose single note has length 0 is empty too (it still holds one note), and a beat
  clip with two steps is **not** empty (a step's length is 12 ticks). It is a non-const member, so the clip pointer
  this package passes around is `MidiClip *`, not `const MidiClip *`.
- a clip with one note per key number 60..71 at the same length gives **no answer at all** (WP-1020 treats all
  twelve pitch classes alike), and a clip of nothing but steps gives no answer either.
- `getGUI()` (`src/gui/GuiApplication.cpp:69`) is null in a unit test: `Engine::init(bool renderOnly)`
  (`src/core/Engine.cpp:58`) never creates a `GuiApplication`, only `lmms`'s own `main` does.

Pitfall, and it decides the shape of this package:
- **A `PianoRoll` cannot be constructed in a test, at all.** Its constructor and destructor are private
  (`include/PianoRoll.h:317-319`, friend `PianoRollWindow` at :528), and building a `PianoRollWindow` offscreen segfaults:
  `PianoRoll::PianoRoll` does `new SimpleTextFloat` (`src/gui/editors/PianoRoll.cpp:283`), whose constructor is
  `QWidget(getGUI()->mainWindow(), Qt::ToolTip)` (`src/gui/widgets/SimpleTextFloat.cpp:38-39`) and `getGUI()` is
  null - measured: `SIGSEGV` in `SimpleTextFloat::SimpleTextFloat` under gdb, right after twelve
  `Error loading icon pixmap` warnings. So no test - yours or a hidden one - may construct a `PianoRoll`, a
  `PianoRollWindow` or any track view. Everything about the selectors must therefore be reachable without a piano
  roll, which is why step 6 puts the work in a static function over the two models.
- `MidiClip::addNote(note)` defaults its second argument to `true` and then dereferences
  `gui::getGUI()->pianoRoll()`: always call `clip->addNote(note, false)` in a test.
- `addNote` keeps `notes()` sorted by position then key, so the order you added notes is not the order you read
  them back.

## Spec - normative (this task file is the contract)

### Files (these 6 files, plus the task file; stage no others)
The size cap for one package is at most 6 changed files and 300 changed source lines (test files and the task file
are not counted). That is why there is no new pair of files for the window: its class is declared in the header of
the one view that opens it and defined in that view's own `.cpp`. LMMS does exactly this for a second window class -
`PianoRollWindow` is declared in `include/PianoRoll.h`, next to `PianoRoll`.
- `include/MidiClipView.h` - the `DetectKeyWindow` class of the Interface section below, declared in
  `namespace lmms::gui` after `MidiClipView`. Add to the existing include block: `<optional>`, `<QWidget>` and
  `"EstimateKey.h"` (the class holds a `std::optional<KeyEstimate>`). Forward-declare `class QLabel;` and
  `class QPushButton;` outside `namespace lmms` (inside it they shadow the real Qt classes) and `class PianoRoll;`
  inside `namespace gui`; `QMenu` is already visible through `ClipView.h`, and `class MidiClip;` is already there.
  `Q_OBJECT`, no export macro (the tests link `lmmsobjs`, an OBJECT library, and `MidiClipView` itself has none).
  Nothing in this file may change except added lines.
- `src/gui/clips/MidiClipView.cpp` - the definitions of `DetectKeyWindow`, at the end of the file inside
  `namespace lmms::gui`; add to the two existing alphabetical include blocks `<QLabel>`, `<QPushButton>`,
  `<QVBoxLayout>` and `"DetectClipKey.h"` (`"GuiApplication.h"`, `"MidiClip.h"` and `"PianoRoll.h"` are already
  there); and the two lines of step 1 at the end of `constructContextMenu`. No new `.cpp` and no change to
  `src/gui/CMakeLists.txt`: the window is compiled as part of this existing file. Nothing in this file may change
  except added lines.
- `include/PianoRoll.h` - the two `setKeyAndScale` declarations of step 6 in the existing `public:` section, plus
  `#include "EstimateKey.h"` in the existing include block. Nothing else.
- `src/gui/editors/PianoRoll.cpp` - the two definitions of step 6, next to `PianoRoll::keyChanged()`. Nothing else.
- `tests/src/core/DetectKeyWindowTest.cpp` (new) - QtTest class `DetectKeyWindowTest`, `QTEST_MAIN(...)` (the
  window is a real widget, so not `QTEST_GUILESS_MAIN`), fixtures built in the test: no project files, no data
  files, no `PianoRoll` and no track view. It reaches the window through `#include "MidiClipView.h"`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/DetectKeyWindowTest.cpp`, in that list's existing sorted
  position.
The four existing files gain lines and nothing else: no removed line, no reformatting, no changed comment.
(+ `TASKS/WP-1029-detect-key-midi-clip.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms { namespace gui {

// declared in include/MidiClipView.h, defined in src/gui/clips/MidiClipView.cpp
class DetectKeyWindow : public QWidget
{
	Q_OBJECT
public:
	DetectKeyWindow( MidiClip* clip, PianoRoll* roll, QWidget* parent = nullptr );

	QString keyText() const;
	QString scoreText() const;
	QString runnerUpText() const;
	QString messageText() const;
	bool hasKey() const;

	static bool canDetectKey( MidiClip* clip );
	static PianoRoll* pianoRoll();
	static void addDetectKeyAction( QMenu* menu, MidiClip* clip, QWidget* parent );
	static DetectKeyWindow* detectKey( MidiClip* clip, PianoRoll* roll, QWidget* parent );

public slots:
	void markInPianoRoll();
};

} } // namespace lmms::gui
```
```cpp
// in class PianoRoll, public section
	void setKeyAndScale( int pitchClass, KeyMode mode );
	static void setKeyAndScale( ComboBoxModel& keyModel, ComboBoxModel& scaleModel,
					int pitchClass, KeyMode mode );
```
`setKeyAndScale` is the only new public name on `PianoRoll`; the instance form is a one-line forward to the static
form (step 6 says why there are two forms of one method).

### Step 1 - the menu item
At the very end of `MidiClipView::constructContextMenu`, after everything the menu already has:
```cpp
	_cm->addSeparator();

	DetectKeyWindow::addDetectKeyAction( _cm, m_clip, this );
```
Nothing may come after those two lines, they stand directly in the function body (in no nested block), there is exactly
one separator before the item, and the item is added exactly once per menu.
`addDetectKeyAction` adds exactly one action - text `tr("Detect key")`, no icon - and nothing else: no separator
(the caller adds it), no second action, no window yet, and a null `menu` is ignored without a crash. Its enabled
state is `canDetectKey(clip)`. Triggering that action runs `detectKey(clip, pianoRoll(), parent)` (step 3): **one**
new window per trigger, parented to the `parent` that was handed to `addDetectKeyAction`.

### Step 2 - which clip can be detected
`canDetectKey(clip)` is exactly `clip != nullptr && !clip->empty()` - LMMS's own emptiness test, the same one the
menu already uses for "Set as ghost in piano-roll". Measured with it: a clip with the A-C-E triad → true; a clip
with no notes → false; a clip whose single note has length 0 (it holds one note) → false; a beat clip with two
steps → true; a null clip → false. No score threshold, no minimum note count, no "too few pitch classes" rule:
whether the notes actually give an answer is WP-1028's business (step 4), not a reason to disable the item.

### Step 3 - the window
`detectKey(clip, roll, parent)` returns null and does nothing at all when `canDetectKey(clip)` is false - no
window, no detection. Otherwise it creates one `new DetectKeyWindow(clip, roll, parent)`, calls `show()`, and
returns it. The constructor is `QWidget( parent, Qt::Window )` - a window of its own, `Qt::NonModal`, never
`setWindowModality`, never a dialog - with window title `tr("Detect key")`. It answers immediately, in the
constructor, through `detectClipKey(clip)`; the clip, its notes, its track and the song are only ever read
(step 7). `pianoRoll()` is the current roll of the running GUI: `getGUI()` and
`getGUI()->pianoRoll()` are both checked for null, and the result is that window's
`findChild<PianoRoll*>()`; with no GUI - a headless run, a test - it returns null.

Lifetime - the rules stated in Context, the ones WP-1012's window follows: the window is parented to the widget that
opened it and is destroyed with it; it never deletes itself (no `Qt::WA_DeleteOnClose`, no `deleteLater` on itself);
`close()` hides it and leaves it alive, so it can be shown again; and one trigger of the menu item creates exactly
one window, so two triggers give two windows.

### Step 4 - what the window says
Four `QLabel`s and one `QPushButton( tr("Mark in piano roll") )`, in a `QVBoxLayout`, in this order: key, score,
runner-up, message, button. That `QVBoxLayout` is the window's own `layout()` and holds exactly these five items, each
added directly with `addWidget`: no stretch, spacer, extra widget, nested layout or container.
- with an answer: exactly three non-empty labels, and the message label empty -
  `tr("Key: %1")` with `keyDisplayName(estimate)`;
  `tr("Score: %1")` with the score written as three decimals, `QString::number(score, 'f', 3)`
  (`arg(score, 0, 'f', 3)` produces the same text);
  `tr("Runner-up: %1 (%2)")` with `keyDisplayName` of the same estimate with `tonic` and `mode` replaced by
  `runnerUpTonic` and `runnerUpMode`, and the runner-up score in the same three-decimal form.
  Measured for the A-C-E triad: `Key: A minor`, `Score: 0.889`, `Runner-up: A major (0.778)`.
- without an answer (`detectClipKey` gave `std::nullopt`): exactly one non-empty label, the message, and its text
  is exactly `tr("No key found.")` - one message, nothing else, the key/score/runner-up labels empty. The button is
  disabled (`setEnabled(false)`) and calling `markInPianoRoll()` on such a window changes nothing and must not crash.
- the button is enabled exactly when there is an answer, and the four getters return the four label texts as they
  are (empty string when that label is empty), `hasKey()` the `std::optional`'s `has_value()`.
- no key name, no mode word and no highlighting may be spelled by this package: in the lines this package **adds** to
  `src/gui/clips/MidiClipView.cpp` and `include/MidiClipView.h` - comments aside, since those files hold upstream code
  too - `major` and `minor` never appear, in any letter case and also not as part of an identifier or a string literal (the names
  come from `keyDisplayName`), and neither do `markSemiTone`,
  `MarkCurrentScale` or `markedSemiTone`.

The chain is read in the check (a `PianoRoll` cannot be built in a test), so write it like this: the constructor connects
the button with `connect( <button>, &QPushButton::clicked, this, &DetectKeyWindow::markInPianoRoll )` and stores `roll`
(`<member>( roll )` or `<member> = roll;`); `detectKey()` creates `new DetectKeyWindow( clip, roll, parent )`; the action's
lambda calls `detectKey( clip, pianoRoll(), parent )`; `pianoRoll()` uses `getGUI()`, `->pianoRoll()` and
`findChild<PianoRoll*>()`; `markInPianoRoll()` calls `<roll>->setKeyAndScale( <...>tonic, <...>mode )` with the estimate's own
`tonic` and `mode` (never the runner-up's). Member and local names are free, the parameter names are those of the Interface.
Those bodies are read without comments and white space. The guard of `markInPianoRoll()` tests the estimate with
`has_value()` (or through `hasKey()`) as well as the roll, before it touches either. Write each definition's return type and
qualified name on one unindented line (`PianoRoll* DetectKeyWindow::pianoRoll()`).

`markInPianoRoll()` is the button's slot: with an answer and a roll, `m_pianoRoll->setKeyAndScale(tonic, mode)` of
the estimate; with no answer, or with a null roll (no GUI), it returns without touching anything.

### Step 5 - detecting changes nothing at all
Detecting and looking at the window change nothing: no `addNote`, `removeNote`, `clearNotes`, `setStep`, no journal
checkpoint, no change to a note's position/length/key/type, the clip's name, length, type, mute or solo, and no
change to the song. Two windows on the same clip answer the same thing.

### Step 6 - the piano roll's own selectors
`PianoRoll::setKeyAndScale(pitchClass, mode)` is one line:
`setKeyAndScale( m_keyModel, m_scaleModel, pitchClass, mode );` - it forwards this roll's own two models to the
static form and does nothing else.
The static form, its definition in the same `src/gui/editors/PianoRoll.cpp`:
- picks the scale entry by exact name: `scaleModel.findText("Major")` for `KeyMode::Major`,
  `scaleModel.findText("Minor")` for `KeyMode::Minor` - the plain names as the `ChordTable` spells them, measured
  at index 1 and index 18 of the piano roll's list. Nothing fuzzy: a list that has no entry named exactly that
  (index -1) changes **neither** model, so a half-applied selection is impossible. Index 0 is a found entry like any
  other: a list that *starts* with the wanted name selects entry 0 - only -1 means "not found". Measured on a
  two-entry list `Major`(0), `Other`(1) starting at value 1: after `(3, KeyMode::Major)` the scale is entry 0
  (`Major`) and the key entry 4.
- `pitchClass` is any `int` and is wrapped into `0..11` by a real modulo 12 - `((pitchClass % 12) + 12) % 12`, so a
  negative pitch class lands on the same note as a positive one - and the key model entry is that value **plus 1**,
  because the key list starts with "No key". Measured on models built exactly like the constructor builds them:
  9 minor → key entry 10 `A`, scale `Minor`; 0 major → 1 `C`, `Major`; 11 major → 12 `B`; 12 → 1 `C`; 23 → 12 `B`;
  -1 → 12 `B`; -12 → 1 `C`; -13 → 12 `B`.
- it touches only those two models: `markSemiTone`, `m_markedSemiTones`, `MarkCurrentScale` and
  `m_semiToneMarkerMenu` appear in neither definition. The models keep their existing connections to
  `keyChanged()`, and *that* is what marks the semitones - this package adds no highlighting code at all, and calls
  no other `PianoRoll` method; it only sets the two models.
Why two forms of one method: a `PianoRoll` cannot be built in a test (the pitfall above), so the only thing a test
can hand over is a pair of `ComboBoxModel`s built the way the constructor fills `m_keyModel` and `m_scaleModel`.
The instance form is what the window calls; the static form is where the work is.

### Step 7 - no new analysis, no new dependency, no network
`detectClipKey` and `keyDisplayName` are called from `src/gui/clips/MidiClipView.cpp`; nothing in this package
re-implements, re-scores, re-orders or second-guesses them, and `EstimateKey.h/.cpp`, `DetectClipKey.h/.cpp` and
their tests are not touched. No new third-party dependency, no include outside Qt and this tree, no network call
anywhere (this package never talks to the sidecar), no new `.mmp`/settings format, no change to the piano roll's
saved `key`/`scale` attributes.

### Your own test must have these seven slots (exact names)
- `can_detect_key_needs_notes` - the four clip cases of step 2, plus the null clip.
- `window_shows_key_score_and_runner_up` - the A-C-E triad: the three lines of step 4 and a live button.
- `no_key_shows_one_message_and_no_button_effect` - the twelve-equal-pitch-class clip: `No key found.`, the other
  three texts empty, the button disabled, and `markInPianoRoll()` changing nothing.
- `window_is_non_modal_and_stays_alive` - title, `Qt::NonModal`, visible, parented, `close()` hides but keeps it
  alive and shown again, and `detectKey` of an empty clip and of a null clip give no window at all.
- `menu_item_is_disabled_for_an_empty_clip` - one action per call, text `Detect key`, enabled for the triad and
  disabled for the empty clip.
- `mark_needs_a_piano_roll` - `DetectKeyWindow::pianoRoll()` is null in a test, and marking through a window built
  with a null roll changes nothing.
- `selectors_point_at_the_detected_key` - the static form on models built exactly like the constructor fills them
  (key: `No key` + the twelve `s_noteStrings`; scale: `No scale` + every `ChordTable` entry with `isScale()`): the
  indices and names measured in step 6, the wrap, a scale list without `Minor` changing neither model, and a scale
  list whose wanted name is entry 0. The fixture must show that `Minor` and `Harmonic minor` are different entries.

## Acceptance criteria
- [ ] Right-clicking a MIDI clip adds `Detect key` as the last item, after one separator, exactly once; the item is
      enabled for the A-C-E triad clip and for a beat clip with steps, and disabled for a clip with no notes and
      for a clip whose only note has length 0 (`MidiClip::empty()`).
- [ ] `canDetectKey` is exactly `clip != nullptr && !clip->empty()`; a null clip is false and gives nothing.
- [ ] Triggering the item on a clip with notes opens exactly one window per trigger (two triggers, two windows):
      title `Detect key`, `Qt::NonModal`, a window of its own (`isWindow()`), visible, parented to the widget the item
      was given. Triggering it on an empty clip, or with a null clip, opens nothing.
- [ ] The A-C-E triad clip shows exactly `Key: A minor`, `Score: 0.889` and `Runner-up: A major (0.778)`
      (three decimals of `+0.888553105` and `+0.777647146`), the message line empty, three non-empty labels, and an
      enabled button named `Mark in piano roll`.
- [ ] The twelve-equal-pitch-class clip (and a clip of nothing but steps) shows exactly one line, `No key found.`,
      the other three texts empty, and a disabled button; calling `markInPianoRoll()` on it does nothing and does
      not crash.
- [ ] Closing the window hides it and keeps it alive: `close()` true, `isVisible()` false, parent unchanged, and
      `show()` shows it again with the same answer; it is never `WA_DeleteOnClose` and never deletes itself, also
      not through a deferred delete posted while closing. The five widgets sit in the layout in step 4's order, and the
      button's `clicked()` is connected to `markInPianoRoll()` by member pointer.
- [ ] Nothing changes while detecting: note count, every note's key, position and length, the clip's name, length and
      mute, and the song's modified flag are the same before and after two windows on the same clip.
- [ ] `PianoRoll::setKeyAndScale(9, KeyMode::Minor)` sets the key selector to entry 10 (`A`) and the scale
      selector to the entry named exactly `Minor` (18 in the measured list) - not `Harmonic minor`;
      `(0, KeyMode::Major)` gives entry 1 (`C`) and `Major` (1).
- [ ] The wrap is a real modulo 12 in both directions: 12 → entry 1, 23 → 12, -1 → 12, -12 → 1, -13 → 12.
- [ ] A scale list with no entry named exactly `Major`/`Minor` leaves both models at their previous values, while a
      list that *starts* with `Major` selects entry 0 and moves the key to pitch class + 1.
- [ ] Neither `setKeyAndScale` definition contains `markSemiTone`, `m_markedSemiTones`, `MarkCurrentScale` or
      `m_semiToneMarkerMenu`, and the added lines of `src/gui/clips/MidiClipView.cpp` contain no `markSemiTone`,
      `MarkCurrentScale` or `markedSemiTone` and no `major`/`minor` word of their own; the instance form is only the
      forward with `m_keyModel, m_scaleModel`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including
      `DetectKeyWindowTest` with the seven slots above.
- [ ] Scope: only the 6 files above, and no new file other than
      `tests/src/core/DetectKeyWindowTest.cpp` (and the task file); `src/gui/CMakeLists.txt` is not touched.
      `tests/CMakeLists.txt` gains exactly one line, in sorted position, and its list is otherwise unchanged; the four
      other existing files gain lines only - no line of theirs is removed or changed; nothing under `EstimateKey`,
      `DetectClipKey` or their tests changes; submodules untouched.

## Out of scope - do NOT touch
- Any analysis: `EstimateKey.h/.cpp`, `DetectClipKey.h/.cpp`, their tests, thresholds, tie-breaking, tempo.
- Any other piano-roll behaviour: the selectors' own lists, `keyChanged`, `markSemiTone`, the marked-semitone
  persistence, `PianoRollWindow`'s saved `key`/`scale`/`chord` attributes, the ghost clip, the strum/quantize tools.
- No second window, no dock, no settings entry, no keyboard shortcut, no tooltip, no status bar message, no icon.
- No tempo/BPM display, no key detection for a whole song, several clips or a track, no "apply to all clips", no
  undo/redo UI, no "change the tuning" anything.
- No test that constructs a `PianoRoll`, a `PianoRollWindow`, a `TrackView` or any other editor widget - it cannot
  work (see the pitfall), and it is not required.
- No network call, no sidecar, no new dependency, no data file.
- No new file: not a `DetectKeyWindow.h`/`.cpp`, not a `src/gui/CMakeLists.txt` line, not a second test file. The
  window class lives in the two `MidiClipView` files (the `PianoRollWindow`-in-`PianoRoll.h` precedent, see Files).

## Git
- Branch `wp-1029-detect-key-midi-clip` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1029: Detect key - the key of a MIDI clip in a window, marked in the piano roll`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1029-detect-key-midi-clip.md` with the handoff
  filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1029-detect-key-midi-clip` from the integration HEAD `36a1862ec`; one commit,
`WP-1029: Detect key - the key of a MIDI clip in a window, marked in the piano roll`. Not pushed, not merged.
Files: the 6 of the Files section plus this task file - nothing else.

`$B` below is `<worktree>/build/lzb.B29Rpn`, the build dir the build tool printed.

### Build - warning-free

```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"
EXIT=0
/home/shubhankar_dgx/qwen-scratch/par/WP-1029-detect-key-midi-clip/build/lzb.B29Rpn

$ grep -ci "warning" $B/lz_build.log
0
```

(The first run of the tool, without `--out`, failed on one compile error in my own new test file - a brace-init
list inside a `QCOMPARE` macro splitting the macro arguments. Fixed in the test; nothing else was touched.)

### Every unit test passes

`lz_build.sh ... --test` runs `ctest --output-on-failure -j8` in `$B/tests`:

```
      Start 12: DetectKeyWindowTest
19/31 Test #12: DetectKeyWindowTest ..............   Passed    0.63 sec
31/31 Test  #3: AiSidecarClientTest ..............   Passed   15.92 sec

100% tests passed, 0 tests failed out of 31
```

Rerun after the fix, same result:

```
$ cd $B/tests && ctest --output-on-failure -j 8 | tail -4
100% tests passed, 0 tests failed out of 31
Total Test time (real) =  15.92 sec
```

### The seven slots of `DetectKeyWindowTest`

```
$ export QT_QPA_PLATFORM=offscreen
$ $B/tests/DetectKeyWindowTest | grep -E "^(PASS|FAIL|Totals)"
PASS   : DetectKeyWindowTest::initTestCase()
PASS   : DetectKeyWindowTest::can_detect_key_needs_notes()
PASS   : DetectKeyWindowTest::window_shows_key_score_and_runner_up()
PASS   : DetectKeyWindowTest::no_key_shows_one_message_and_no_button_effect()
PASS   : DetectKeyWindowTest::window_is_non_modal_and_stays_alive()
PASS   : DetectKeyWindowTest::menu_item_is_disabled_for_an_empty_clip()
PASS   : DetectKeyWindowTest::mark_needs_a_piano_roll()
PASS   : DetectKeyWindowTest::selectors_point_at_the_detected_key()
PASS   : DetectKeyWindowTest::cleanupTestCase()
Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 537ms
```

What the run prints while it checks (the answers the window and the selectors actually gave):

```
QDEBUG : ...::window_shows_key_score_and_runner_up() the clip answers A minor, score 0.888553105,
         runner-up 9/major at 0.777647146
QDEBUG : ...::window_shows_key_score_and_runner_up() the window says: "Key: A minor" |
         "Score: 0.889" | "Runner-up: A major (0.778)"
QDEBUG : ...::no_key_shows_one_message_and_no_button_effect() no key: the window says only "No key found."
QDEBUG : ...::window_is_non_modal_and_stays_alive() two triggers of the item opened two windows
QDEBUG : ...::window_is_non_modal_and_stays_alive() shown again after close(): still "Key: A minor"
QDEBUG : ...::menu_item_is_disabled_for_an_empty_clip() item "Detect key" enabled=1 for clip 3 notes
QDEBUG : ...::menu_item_is_disabled_for_an_empty_clip() item "Detect key" enabled=1 for clip 2 notes
QDEBUG : ...::menu_item_is_disabled_for_an_empty_clip() item "Detect key" enabled=0 for clip 0 notes
QDEBUG : ...::menu_item_is_disabled_for_an_empty_clip() item "Detect key" enabled=0 for clip 1 notes
QDEBUG : ...::menu_item_is_disabled_for_an_empty_clip() item "Detect key" enabled=0 for clip none
QDEBUG : ...::mark_needs_a_piano_roll() no GUI here: pianoRoll() is null and marking changes nothing
QDEBUG : ...::selectors_point_at_the_detected_key() the scale list is: No scale, Major, Harmonic minor,
         Melodic minor, Diminished, Major bebop, Dominant bebop, Arabic, Enigmatic, Neopolitan,
         Neopolitan minor, Hungarian minor, Dorian, Phrygian, Lydian, Mixolydian, Aeolian, Locrian,
         Minor, Chromatic, Half-Whole Diminished, Phrygian dominant, Persian
QDEBUG : ...::selectors_point_at_the_detected_key() the detected key points the selectors at key entry
         10 "A" and scale entry 18 "Minor"
```

### Acceptance criteria, one by one

1. **Menu item last, after one separator, exactly once; enabled per `empty()`.** The whole of the change to
   `constructContextMenu` (its last lines, standing directly in the body, one separator, nothing after):
   ```
   $ sed -n '/Clone Steps/,/^}/p' src/gui/clips/MidiClipView.cpp
   			tr( "Clone Steps" ), m_clip, SLOT(cloneSteps()));
   	}

   	_cm->addSeparator();

   	DetectKeyWindow::addDetectKeyAction( _cm, m_clip, this );
   }
   ```
   The item itself is checked in `menu_item_is_disabled_for_an_empty_clip`: exactly one item per call, text
   `Detect key`, icon null, last in the menu, enabled for the triad (3 notes) and the two-step beat clip,
   disabled for no notes, for a single note of length 0 and for a null clip; `addDetectKeyAction(nullptr, ...)`
   is ignored. (A `MidiClipView`/track view cannot be constructed here - it needs a GUI - so the two lines above
   are read as they are compiled and the item is exercised through `addDetectKeyAction`.)
2. **`canDetectKey` is exactly `clip != nullptr && !clip->empty()`** - the body, and `can_detect_key_needs_notes`
   asserts `clip.empty()` next to it for all four clips plus the null one (output above).
3. **One window per trigger, non-modal, its own, visible, parented; nothing for an empty or null clip** -
   `window_is_non_modal_and_stays_alive`: two `activate(QAction::Trigger)` on the item give exactly two
   `DetectKeyWindow` children of the parent that was handed to `addDetectKeyAction`; `windowTitle()` is
   `Detect key`, `windowModality()` `Qt::NonModal`, `isWindow()` and `isVisible()` true, `parentWidget()` is
   that parent; `detectKey(&emptyClip, ...) == nullptr` and `detectKey(nullptr, ...) == nullptr`, and the window
   count is still 2 afterwards.
4. **The triad's three lines** - `Key: A minor`, `Score: 0.889`, `Runner-up: A major (0.778)`, `messageText()`
   empty, 4 labels with exactly 3 non-empty, one button `Mark in piano roll`, enabled; the window's own layout
   (`layout()->parentWidget() == window`, `count() == 5`) holds exactly, in step 4's order, the four label texts
   and the button - compared as one `QStringList`.
5. **No answer gives one line** - twelve pitch classes alike, and a clip of nothing but steps: `No key found.`
   only, the other three texts empty, one non-empty label, button disabled, `markInPianoRoll()` and a press of
   the disabled button change nothing and do not crash.
6. **Closing hides and keeps alive** - `close()` true, `isVisible()` false, `WA_DeleteOnClose` false, parent
   unchanged, a `DeferredDelete` flush afterwards leaves the `QPointer` alive, `show()` shows it again with the
   same `Key: A minor`. The button is wired by member pointer
   (`connect( m_markButton, &QPushButton::clicked, this, &DetectKeyWindow::markInPianoRoll );`), and pressing it
   with no piano roll changes nothing.
7. **Nothing changes while detecting** - `snapshot()` (clip name, length, type, mute, solo, the song's modified
   flag, every note's key/position/length/type) is compared before and after two windows and a button press:
   equal, and the second window answers the same as the first.
8. **The selectors land on the key** - on models built like the constructor fills `m_keyModel`/`m_scaleModel`
   (13 keys, 23 scales, the printed list above): `(9, Minor)` → key entry 10 `A`, scale entry 18 `Minor` with
   `Harmonic minor` found separately at 2 and `findText("minor")` == -1; `(0, Major)` → entry 1 `C`, `Major` (1).
9. **Wrap in both directions** - 12 → 1, 23 → 12, -1 → 12, -12 → 1, -13 → 12 (with 9 → 10 and 11 → 12 in the
   same table), each checked on freshly built models.
10. **Exact-name scale lookup** - a scale list with no entry named exactly `Minor` leaves both models at their
    previous values (key 5, scale 1); a two-entry list `Major`(0), `Other`(1) starting at value 1 selects entry 0
    and moves the key to 4 for pitch class 3.
11. **No highlighting code, no key names of its own**:
    ```
    $ sed -n '/^void PianoRoll::setKeyAndScale/,/^}/p' src/gui/editors/PianoRoll.cpp \
        | grep -c "markSemiTone\|m_markedSemiTones\|MarkCurrentScale\|m_semiToneMarkerMenu"
    0
    $ git diff -U0 include/MidiClipView.h src/gui/clips/MidiClipView.cpp | grep '^[+-]' | grep -v '^[+-][+-]' \
        | grep -ic "major\|minor\|markSemiTone\|MarkCurrentScale\|markedSemiTone"
    0
    ```
    The instance form is only the forward:
    ```
    void PianoRoll::setKeyAndScale( int pitchClass, KeyMode mode )
    {
    	setKeyAndScale( m_keyModel, m_scaleModel, pitchClass, mode );
    }
    ```
12. **Scope**:
    ```
    $ git diff --numstat        # added  deleted  file
    63	0	include/MidiClipView.h
    10	0	include/PianoRoll.h
    159	0	src/gui/clips/MidiClipView.cpp
    28	0	src/gui/editors/PianoRoll.cpp
    1	0	tests/CMakeLists.txt
    ```
    Zero deleted lines in every existing file, `tests/CMakeLists.txt` gains exactly the one line
    `src/core/DetectKeyWindowTest.cpp` in the list's sorted place, `src/gui/CMakeLists.txt` is untouched, the only
    new file is `tests/src/core/DetectKeyWindowTest.cpp`, nothing under `EstimateKey`/`DetectClipKey` or their
    tests changed, submodules untouched. 251 changed source lines (the test file and this file are not counted).

### Notes for the review

- The window class lives in the two `MidiClipView` files as the Files section requires (the `PianoRollWindow` in
  `PianoRoll.h` precedent); no new pair of files, no `src/gui/CMakeLists.txt` line, and its `Q_OBJECT` is moc'ed
  by `CMAKE_AUTOMOC` in `lmmsobjs`.
- `DetectKeyWindow::pianoRoll()` reads `getGUI()->pianoRoll()`, which is a `PianoRollWindow*` here, and returns
  that window's `findChild<PianoRoll*>()` - the widget whose models are marked. With no GUI it returns null, which
  `mark_needs_a_piano_roll` shows.
- No `PROPOSE:` notes; nothing outside the package's scope needed to change. No `BLOCKED:` - nothing took longer
  than a few minutes.

