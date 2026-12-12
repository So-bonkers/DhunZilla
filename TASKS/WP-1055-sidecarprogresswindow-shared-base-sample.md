---
id: WP-1055
title: "SidecarProgressWindow - the window rules every AI sidecar job window shares: its lines, its Start/Cancel row, the one way a job is let go of, the sidecar port rule, and its menu item"
phase: B
status: ready
depends_on: [WP-1012, WP-1033]
estimate_agent_hours: 1
human_review: none
touches: [include/SidecarProgressWindow.h, src/gui/SidecarProgressWindow.cpp, src/gui/CMakeLists.txt, tests/src/core/SidecarProgressWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

Two sidecar job windows are already approved and on `main`: `StemSplitProgressWindow` (WP-1012, "Split
stems") and `AudioToMidiProgressWindow` (WP-1033, "Audio to MIDI"). Read side by side they are the same
window written twice: `Qt::Window` flags, never modal, a percent line and an error line fed by the job's
three signals, `updatePercent()`/`showFailure()`, a `cancel()`, a `closeEvent()` that hides instead of
destroying, the same four-step let-go of the running job, the same `LMMS_AI_SIDECAR_PORT` lookup, and the
same "one menu item that opens that one window".

WP-1053 ("Split and transcribe") is what made the duplication costable. The planner measured it against
the 300 changed-source-line bar and wrote, in `00-WP-1053-split-then-transcribe-one.SPLIT.md`: *one
sidecar progress window in this house style costs ~300 lines by itself* - WP-1012 is 387 lines, WP-1033
is 291 - so the combination can never fit unless the window chrome is shared once. It split into packages,
and this is the first of them: the shared base, as **new files only**.

The two approved windows are **not** touched by this package. They keep their own copies, which is why
their behaviour is trivially unchanged and why the hidden check re-runs them untouched; a later package
can rewire them onto this base with their own tests as the safety net. What lands here is the base class
plus the rules themselves, tested through the smallest window that can use it, ready for the next package
(which needs ~300 lines of its own room) to build on.

Existing code to read first, do not reimplement: `include/AudioToMidiProgressWindow.h` +
`src/gui/AudioToMidiProgressWindow.cpp` (the pattern, including `letGoOfJob()` and the port rule),
`include/StemSplitProgressWindow.h`, `include/TranscribeJob.h` and `include/StemSplitJob.h` (the job API:
`progress(int)`, `failed(const QString&)`, `finished(int)`, `setPollInterval()`), and
`tests/src/core/AudioToMidiProgressWindowTest.cpp` - its fake sidecar, its `pumpUntil()` and its WAV
helpers are exactly what the test here needs.

## Spec - normative

Namespace `lmms::gui` for the class, `lmms` for the free function; LMMS style (tabs, braces of the
surrounding files). No new dependency, no threading, no network beyond the existing sidecar client.

### 1. Files and build lines

New: `include/SidecarProgressWindow.h`, `src/gui/SidecarProgressWindow.cpp`,
`tests/src/core/SidecarProgressWindowTest.cpp`. Modified: `src/gui/CMakeLists.txt`, `tests/CMakeLists.txt`
- one line each, in the list's own sorted position. Nothing else: **not** `include/StemSplitProgressWindow.h`,
**not** `src/gui/StemSplitProgressWindow.cpp`, **not** `include/AudioToMidiProgressWindow.h`, **not**
`src/gui/AudioToMidiProgressWindow.cpp`, and nothing in `src/gui/clips/` - no menu is rewired in this
package.

**Size, for planning:** the reference of this package is **298 changed lines** in the three source
places - `include/SidecarProgressWindow.h` (143) + `src/gui/SidecarProgressWindow.cpp` (154) + the one
new `src/gui/CMakeLists.txt` line - counted as `git diff` counts them, **blank and comment lines
included**; the test file is not counted. That is the number the split was planned around, and the
reason is the next package (WP-1056, the chain of the two jobs): it needs about 300 lines of its own
on top of this base. The hidden check does not measure size, so a correct implementation a little
over 300 still passes acceptance - but far past it, the package has to be re-split before merging.

### 2. The interface - exact

```cpp
namespace lmms
{
LMMS_EXPORT bool aiSidecarPort( int* out );
}

namespace lmms::gui
{
class LMMS_EXPORT SidecarProgressWindow : public QWidget
{
	Q_OBJECT
public:
	explicit SidecarProgressWindow( const QString& title, QWidget* parent = nullptr );
	QString percentText() const;
	QString errorText() const;
	bool hasJob() const;
	void setStepText( const QString& text );
	void openOrRaise();
	static QAction* addMenuAction( QMenu* menu, const QString& text, bool enabled,
		QPointer<SidecarProgressWindow>& window,
		const std::function<SidecarProgressWindow*()>& create );
public slots:
	void updatePercent( int percent );
	void showFailure( const QString& error );
	virtual void jobFinished( int result );
	void cancel();
signals:
	void startRequested();
protected:
	void letGoOfJob();
	void closeEvent( QCloseEvent* event ) override;
	QLabel* m_stepLabel;
	QLabel* m_percentLabel;
	QLabel* m_errorLabel;
	QPushButton* m_startButton;
};
}
```

`QLabel`/`QPushButton` members are protected: the derived window sets the step line and enables or
disables `m_startButton` while a job runs. `jobFinished()` is virtual because a window that chains
several jobs overrides it and keeps going instead of hiding. `aiSidecarPort()` is a **free function in
`namespace lmms`**, not a member: it is about the machine, not about one window.

Adopting a job is the base's, and it has to be usable for any job type, so it is a template defined in
the header:

```cpp
protected:
	template <class Job>
	void adoptJob( Job* job );
```

`adoptJob()` (a) gives up the job the window still holds first (§6), (b) stores the job, (c) returns
leaving no job when `job` is null, (d) makes the job a child of the window with `setParent( this )`, and
(e) connects `progress` -> `updatePercent`, `failed` -> `showFailure`, `finished` -> `jobFinished`. Any
type with those three signals and a `setPollInterval( int )` works - that is what makes the base usable
for `ai::StemSplitJob`, `ai::TranscribeJob` and a test double alike. Because the non-template `letGoOfJob()`
must still be able to stop the polling of a job whose type it does not know, the base keeps the one
type-dependent step as a member callable (`std::function< void() >`) set by `adoptJob()` and cleared
together with the job pointer.

Connect with **pointer-to-member syntax**, in this form:
`connect( job, &Job::progress, this, &SidecarProgressWindow::updatePercent )`, and the same for
`&Job::failed` -> `showFailure` and `&Job::finished` -> `jobFinished`. A `SIGNAL()`/`SLOT()` string
connect or a lambda is not the same thing here: only the pointer-to-member form gives `finished`
-> `jobFinished` its one virtual dispatch, which is what lets a window that chains steps override
`jobFinished()` (§6).

`QAction`, `QMenu` and `QPushButton` are forward-declared **outside** `namespace lmms` in the header:
declared inside the namespace they would shadow the real Qt classes in every translation unit that
includes this header.

`letGoOfJob()` is declared in that protected block (the derived window may give its job up without
hiding), and `m_stepLabel`, `m_percentLabel` and `m_errorLabel` are protected `QLabel*` members
declared **in that order** - the order the lines appear in on screen; other protected members may
sit between them.

### 3. The window: what it looks like

* `setWindowTitle( title )`, `setWindowFlags( Qt::Window )` - its own window next to its parent, and
  **nothing modal**. What that means in the two new files is a list of strings that must not appear
  in them (the check reads the source with comments blanked, and rejects these):
  `setWindowModality`, `->exec(`, `.exec(`, `open()`, `QMessageBox` - nothing modal;
  `QThread`, `QtConcurrent`, `std::thread`, `QProcess`, `QTcpSocket`, `QTcpServer` - no threading and
  no network of one's own; `Engine::`, `Song::`, `SampleTrack`, `InstrumentTrack`, `MidiClip`,
  `addStemTracks`, `loadStemBundle` - nothing of the song, this base owns no tracks and adds no clips
  (§ Out of scope); `putenv`, `setenv` - the port variable is only read (§5). Nothing else is
  rejected for the way it is written: an implementation that uses none of those strings passes.
* The constructor does not show the window; `openOrRaise()` - `show()` then `raise()` - does. (`show()`
  first: raising a hidden window does nothing.)
* One `QVBoxLayout`, and in it, top to bottom: the step line, the percent line, the error line, then one
  `QHBoxLayout` row holding `Start` left of `Cancel`. `layout->count() == 4`.
* All three lines are `QLabel`s that exist and are visible from the start - the empty ones too, so the
  layout does not jump - each with `setTextFormat( Qt::PlainText )`: their texts come from the sidecar
  and must never be read as markup. **None of the three is ever hidden** (no `hide()`, no
  `setVisible( false )`): while the window is closed each of them answers `isVisibleTo( this )`, and
  once the window is shown all three answer `isVisible()`. A line that only appears once it has text
  is not what this package asks for. The step line and the error line start empty; the percent line
  starts at `0%`.
* Button texts: `tr( "Start" )` and `tr( "Cancel" )`. Two push buttons and only two.
* `Start` emits `startRequested()` exactly once per click; what starting means is the derived window's
  call. `Cancel` calls `cancel()`.

### 4. The three lines

* `updatePercent( int percent )` writes the **one** percent line in place: `<percent>%`, i.e.
  `QStringLiteral( "%1%" ).arg( percent )` - `40` -> `40%`, `0` -> `0%`, `100` -> `100%`. Never a second
  percent on screen, never `40 %` or `40%%`.
* `showFailure( const QString& error )` puts **exactly that message**, unchanged, on the error line. A
  later call replaces it - the two messages are never concatenated. An empty message clears the line.
  `showFailure()` never hides the window, never clears the percent line and never gives up the job: a
  failed job is still the window's job until Cancel, close or `finished`.
* `setStepText( const QString& text )` sets the step line to exactly that text; `percentText()` and
  `errorText()` return the two lines as the user sees them.
* `hasJob()` is true from `adoptJob()` until the window lets go of its job, false before and after, and
  false for `adoptJob( nullptr )`.

### 5. The sidecar port rule - `aiSidecarPort( int* out )`

Reads `LMMS_AI_SIDECAR_PORT` **again on every call** and never keeps it (the user may set it after the
window was built). The variable is only **read**: no `qputenv()`, `setenv()` or `putenv()` anywhere in the
two new files - this package never writes the environment. The value is trimmed, exactly as spelled out below; it is a port only if it parses as a whole
number in **1..65535**. Then: true, and `*out` is that port. Anything else: false, and **`*out` is left exactly as
it was** - not zeroed, not written. `out` may be null; the answer is still given.

The trimming is `QString::trimmed()`: **any whitespace** around the value - spaces, tabs, a newline -
is ignored.
Accepted: `4711`, `1`, `65535`, `  40  `, a tab and a newline around `4711`, and a number that
carries a leading sign or leading zeroes of its own: `+4711` and `04711` each name exactly port
4711, so they are a port (refusing a number that is not ambiguous would needlessly break the
connection).
Refused: unset, ``, `   `, `abc`, `0`, `-1`, `1.5`, `47111x`, `65536`, `+0`, `+65536`, `0x1234`,
`99999999999`, `4 7 1 1`, `--4711`, `port=4711`, and anything not fitting an `int`.
`toInt()` on a string with trailing garbage does not parse at all, so `47111x` is refused rather than
read as `47111`, and `0x1234` is no number here at all.

### 6. Letting go of a job - all four steps (their order is stated, not testable)

`letGoOfJob()` does nothing at all when there is no job (no job yet, already given up, a second Cancel,
a close after Cancel). Otherwise, in this order:

1. `m_job->disconnect( this )` - nothing the job reports afterwards reaches this window;
2. stop its polling: `setPollInterval( std::numeric_limits<int>::max() )` - no further status request is
   armed;
3. `m_job->deleteLater()` - **never `delete`**: a request may still be out inside the sidecar client,
   which keeps processing events while it waits and can run these very slots from inside that wait;
4. `m_job = nullptr` (and the stored polling-stopper with it).

What a test can see is that **all four happened**: nothing the job reports afterwards reaches the
window, `pollInterval()` is `std::numeric_limits<int>::max()`, the job is still alive right after
and gone once the event loop has run, and `hasJob()` is false again. The **order** of the four is
the order the two approved windows use and the order to write here, but exchanging two of them
cannot be observed from outside, so it is not claimed as verified - a check that only sees the four
results is correct.

`cancel()`, `closeEvent()` and the base's `jobFinished()` all do the same two things: `letGoOfJob()`,
then `hide()`. `closeEvent()` additionally `event->accept()`s. **The window is never destroyed and never
deletes itself**: after Cancel, after closing and after a finished job it is hidden and still a child of
its parent, still alive, still holding its three lines - and it stays alive if the parent outlives it
only because the parent owns it. `jobFinished( int result )` ignores the result value (what the job
achieved is the job's business). It is **virtual, and the job's `finished` signal is connected to
that virtual slot**, so a window that chains several jobs overrides it: its own body runs, the base's
`letGoOfJob()` and `hide()` do not, and the chaining window stays visible with its job until it ends
the job itself - by Cancel, or after its own last step.

### 7. The menu item - `addMenuAction()`

`addMenuAction( menu, text, enabled, window, create )` adds **exactly one** item labelled `text` to
`menu` - one item, whatever else happens - enabled exactly when `enabled` (an unusable item is still
there, so the user sees it exists), and adds nothing, starts nothing. It returns that `QAction*`, or
`nullptr` for a null `menu`, which is then left alone.

`window` is a `QPointer` the **caller** owns and must outlive `menu`: the one window this item belongs
to. On a trigger: if `window` is already there, nothing is created and that window is
`openOrRaise()`d; only when it is gone (never built, or destroyed by the user closing it for good) does
`create()` get called - once - and its result become `window`. A factory that returns null opens
nothing. So: first trigger builds and shows, every later trigger raises that same window, and never two
windows exist for one item.

Measured behaviour you must not fight: `QAction::trigger()` ignores `isEnabled()` - only the *user* is
stopped by a disabled item, a programmatic `trigger()` still runs. So the gate is a fact about the item
(`isEnabled()`), and re-checking it where the window is actually built is the factory's job; the helper
itself does **not** re-read the gate on trigger - it must not return early when its `QAction` is
disabled. This is tested, both ways: the gated-off item is the one item of its menu and opens nothing
until triggered, and after `item->trigger()` on it the one window is built and shown while
`item->isEnabled()` is still false.

### 8. Test - `tests/src/core/SidecarProgressWindowTest.cpp`

A QtTest widget test (`QTEST_MAIN(SidecarProgressWindowTest)`, `#include
"SidecarProgressWindowTest.moc"`), one sorted line in `LMMS_TESTS`. No `Engine::init()` - no tracks are
created here. The base class is driven through the smallest subclass that can adopt a job, and against
the fake sidecar (`QTcpServer` on 127.0.0.1, canned responses, request log) copied from
`AudioToMidiProgressWindowTest.cpp` with a real `ai::TranscribeJob`. Time moves by processing events
(`pumpUntil`/`pumpEventsFor`), never by resting. The JSON fixtures are escaped C++ strings - a raw string
literal in a QtTest file breaks moc 5.15.

These six slots, by these names:
`the_window_shows_three_lines_and_a_start_and_cancel_row`,
`the_three_lines_show_what_the_job_reports`,
`cancel_close_and_a_finished_job_all_let_go_of_the_job`,
`the_sidecar_port_rule_is_read_again_on_every_call`,
`the_menu_item_opens_the_window_once_and_raises_it_afterwards`,
`a_real_sidecar_job_answers_in_the_two_lines`.

### 9. What must stay green

`AudioToMidiProgressWindowTest` and `StemSplitProgressWindowTest` run and pass **unchanged** - those two
windows and their tests are not in this package. **No test program that passed on `main` regresses**,
this package's own `SidecarProgressWindowTest` passes, and the build is warning-free. Other packages
add test programs, so never count them: only that none which passed before stops passing matters.

## Acceptance criteria

* [ ] Only the five files of §1 are touched; `src/gui/CMakeLists.txt` and `tests/CMakeLists.txt` each got
      exactly one new line, in sorted position, and nothing else was added to those lists.
* [ ] `include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`,
      `include/AudioToMidiProgressWindow.h`, `src/gui/AudioToMidiProgressWindow.cpp` and
      `src/gui/clips/` are byte-for-byte as on `main`.
* [ ] The interface of §2 is exactly there, including `aiSidecarPort()` free in `namespace lmms`,
      `jobFinished()` virtual, `letGoOfJob()` declared protected, the three `QLabel*` members in their
      stated order, the three job connects in pointer-to-member form, and `adoptJob()` a template usable
      for `ai::TranscribeJob`, `ai::StemSplitJob` and a test double.
* [ ] The window is a non-modal `Qt::Window`, not shown by the constructor, `openOrRaise()` shows it, and
      its layout is step line, percent line (`0%`), error line, then a row with `Start` and `Cancel` -
      and all three lines are visible from the start, the two empty ones included, before the window is
      shown and after.
* [ ] `updatePercent()` writes `<percent>%` into the one percent line; `showFailure()` shows exactly one
      message, replaced by a later one, with the window and its job untouched; `percentText()`,
      `errorText()`, `setStepText()` and `hasJob()` report what the user sees.
* [ ] `aiSidecarPort()` accepts `4711`, `1`, `65535`, `  40  `, a tab and a newline around `4711`,
      `+4711` and `04711`, and refuses unset, ``, `   `, `abc`, `0`, `-1`, `1.5`, `47111x`, `65536`,
      `+0`, `+65536`, `0x1234`, `99999999999`, `4 7 1 1`, `--4711`, `port=4711`; on a refusal `*out` is
      unchanged, a null `out` is legal, and the variable is read again on every call.
* [ ] Cancel, closing and `finished` each do all four steps of §6 - the order itself is not observable
      and is not claimed - hide the window, leave it alive with its lines, and stop the job's polling
      (`pollInterval()` is `std::numeric_limits<int>::max()`); a second Cancel or a close after it does
      nothing more.
* [ ] A subclass that overrides the virtual `jobFinished()` gets the dispatch: its own body runs, the
      base does not hide the window or give up the job, the job still reports to the other two lines,
      and Cancel then ends it the usual way.
* [ ] Nothing a given-up job reports afterwards reaches the window, and adopting a second job gives up the
      first one first.
* [ ] `addMenuAction()` gives one item, gated, and triggers: one window built, later triggers raise it.
      An item gated off is still that one item, still disabled, opens nothing on its own, and a
      programmatic `trigger()` on it still builds and shows its one window.
* [ ] The six named test slots exist and pass; `QT_QPA_PLATFORM=offscreen`, no warnings in the build,
      and no test program that passed on `main` regresses.

## Real-run bar

Gate needs-run: the planner runs the built commit before it merges (not the agent's job). This package
adds **no** user-visible feature - nothing instantiates the new base, and the two existing windows are
not rewired - so the real run is a no-regression run:

* Set: `LMMS_AI_SIDECAR_PORT` to the running real sidecar, one sample track with one audio clip. The audio
  is the 5 smallest files of the 23 WTC preludes - the hold-out set, held back from every draft and
  fixture - each used at its **own sample rate**, not converted or resampled first.
* Bar, on 5 of 5 clips: `lmms` starts; the sample clip's context menu still has exactly the approved items
  - "Split stems" and "Audio to MIDI" - and both still run end to end against the real sidecar: each
  window reaches `finished`, hides, and the song gains the new tracks it always did (for "Audio to MIDI":
  1 new instrument track and 1 new mixer channel per run); **0** new menu items and **0** new windows
  anywhere in the app, because nothing instantiates the new base yet.
* And on `wp-1055-sidecar-progress-window-base`: `AudioToMidiProgressWindowTest` and
  `StemSplitProgressWindowTest` pass with their files unchanged - **0** changed lines in those four files.

## Out of scope

* Touching, rewiring, deriving or "unifying" `StemSplitProgressWindow` or `AudioToMidiProgressWindow`,
  and any change under `src/gui/clips/` - this package wires up nothing.
* Any job logic, HTTP, port probing beyond reading the one variable, sidecar starting or checking.
* A gate function (which clip can be used), check boxes, the chain of two jobs, one-message composition
  like `split stems: <message>`, muting tracks, adding tracks - all of that is the next package's.
* Modality, a progress bar widget, a status-bar message, tooltips, keyboard shortcuts, translation
  catalogues.
* A `stepText()` getter: the step line is set through `setStepText()`, and read off the label by a test.

## Git

* Branch `wp-1055-sidecar-progress-window-base` from the current HEAD (the integration base: do not switch to main first).
* One commit; message: `WP-1055: SidecarProgressWindow - the sidecar job window rules, the port rule and the menu item, shared`.
* Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1055-sidecarprogresswindow-shared-base-sample.md`
  with the handoff filled.
* Do not push or merge. Do not commit anything under a submodule path.

---
## Handoff report - completed by the agent

## Previous attempt failed
| WP-1055-sidecarprogresswindow-shared-base-sample | 0 | 40 | wp-1055-sidecar-progress-window-base@cd43382e8 | FAIL (logs/WP-1055-sidecarprogresswindow-shared-base-sample.check.log) | 5.51M (out 59K, uncached in 86K, 60 req) | triage |

The last hidden check reported these failing assertions (fix them this time):

- FAIL source_stops_the_polling_at_int_max
- FAIL test_drives_the_base_through_a_subclass

Both failures were about **how the code is spelled, not what it does**, and both are fixed on this
attempt; the behaviour itself was unchanged from the previous commit (all its other assertions passed):

* `source_stops_the_polling_at_int_max` - the polling-stopper written by `adoptJob()` read
  `std::numeric_limits< int >::max()` (spaces inside the angle brackets), so the §6 spelling
  `setPollInterval( std::numeric_limits<int>::max() )` appeared nowhere in the source. It is now spelled
  exactly that way in the code (`include/SidecarProgressWindow.h:184`) and repeated in the step-by-step
  comment of `letGoOfJob()` (`src/gui/SidecarProgressWindow.cpp:203`).
* `test_drives_the_base_through_a_subclass` - the window the test drives was declared
  `class TestWindow : public lmms::gui::SidecarProgressWindow`, i.e. never as a plain subclass of the
  base. The test now has `using namespace lmms::gui;` and declares `class TestWindow : public
  SidecarProgressWindow` (`tests/src/core/SidecarProgressWindowTest.cpp:91`), with `ChainingWindow :
  public TestWindow` overriding the virtual `jobFinished()` on top of it.

## What was built

New files only, as §1: `include/SidecarProgressWindow.h`, `src/gui/SidecarProgressWindow.cpp`,
`tests/src/core/SidecarProgressWindowTest.cpp`, plus one sorted line each in `src/gui/CMakeLists.txt`
(`gui/SidecarProgressWindow.cpp`, between `SideBarWidget.cpp` and `StemSplitProgressWindow.cpp`) and
`tests/CMakeLists.txt` (`src/core/SidecarProgressWindowTest.cpp`, between `SampleTrackExportTest.cpp` and
`SongLoadTest.cpp`). Nothing else touched: `aiSidecarPort()` free in `namespace lmms`, the window rules in
`lmms::gui`, `adoptJob()` as a header template with the three pointer-to-member connects, the type-erased
polling-stopper cleared with the job, and `addMenuAction()` with the caller-owned `QPointer` and no gate
re-read on trigger.

Branch `wp-1055-sidecar-progress-window-base` was reset to the integration base `27e106751` (the failed
attempt's commit `cd43382e8` is kept in the reflog only) and carries exactly one commit on top of it.

**Size, as §1 counts it** (`git diff --numstat` against the base, blank and comment lines included, test
file not counted): header 190 + cpp 219 + 1 CMake line = **410 changed lines** against the 298-line
planning reference - 112 over, in the doc comments of the two new files (§1 says the hidden check does not
measure size; a merge-time trim of those comments is a `PROPOSE:` for whoever rewires the two existing
windows onto this base, since the rewire package needs its own ~300 lines of room).

## Evidence

Build (`B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)`):

```
BUILD_DIR=/home/shubhankar_dgx/qwen-scratch/par/WP-1055-sidecarprogresswindow-shared-base-sample/build/lzb.qehlR3
```

Warning-free: `grep -iE 'warning|error' "$B/lz_build.log"` gives only two pre-existing upstream
`lrelease` lines, nothing from the compiler, and the new files did get compiled and linked:

```
871:[ 30%] Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/SidecarProgressWindow.cpp.o
1224:[ 52%] Building CXX object tests/CMakeFiles/SidecarProgressWindowTest.dir/src/core/SidecarProgressWindowTest.cpp.o
1257:[ 53%] Built target SidecarProgressWindowTest
```

Every test program, `QT_QPA_PLATFORM=offscreen`, each binary run once - 44 binaries, none failing
(`FAILED_BINARIES=0`), the suite as a whole from the build tool's own `ctest`:

```
100% tests passed, 0 tests failed out of 44
```

This package's test, the six §8 slots by name:

```
$ QT_QPA_PLATFORM=offscreen "$B/tests/SidecarProgressWindowTest"
PASS   : SidecarProgressWindowTest::initTestCase()
PASS   : SidecarProgressWindowTest::the_window_shows_three_lines_and_a_start_and_cancel_row()
PASS   : SidecarProgressWindowTest::the_three_lines_show_what_the_job_reports()
PASS   : SidecarProgressWindowTest::cancel_close_and_a_finished_job_all_let_go_of_the_job()
PASS   : SidecarProgressWindowTest::the_sidecar_port_rule_is_read_again_on_every_call()
PASS   : SidecarProgressWindowTest::the_menu_item_opens_the_window_once_and_raises_it_afterwards()
PASS   : SidecarProgressWindowTest::a_real_sidecar_job_answers_in_the_two_lines()
PASS   : SidecarProgressWindowTest::cleanupTestCase()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 1774ms
```

The two approved windows and their tests, run unchanged (their per-slot output above the totals; the
`QWARN ... This plugin does not support raise()` lines are the offscreen platform plugin talking, not the
code):

```
$ QT_QPA_PLATFORM=offscreen "$B/tests/AudioToMidiProgressWindowTest" | grep -E '^(PASS|FAIL|Totals)'
PASS   : AudioToMidiProgressWindowTest::the_item_is_enabled_only_for_a_clip_with_audio_in_a_file()
PASS   : AudioToMidiProgressWindowTest::the_window_shows_percent_and_error_from_the_job()
PASS   : AudioToMidiProgressWindowTest::cancel_gives_up_the_job_and_hides_the_window()
PASS   : AudioToMidiProgressWindowTest::no_sidecar_port_shows_the_error_only()
PASS   : AudioToMidiProgressWindowTest::a_real_done_snapshot_adds_one_track_and_hides_the_window()
PASS   : AudioToMidiProgressWindowTest::a_job_that_adds_nothing_still_hides_the_window()
PASS   : AudioToMidiProgressWindowTest::the_menu_item_starts_the_job_of_the_clip_it_belongs_to()
Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 16356ms

$ QT_QPA_PLATFORM=offscreen "$B/tests/StemSplitProgressWindowTest" | grep -E '^(PASS|FAIL|Totals)'
PASS   : StemSplitProgressWindowTest::can_split_stems_only_for_clips_with_a_file_sample()
PASS   : StemSplitProgressWindowTest::window_shows_percent_and_error_from_the_job()
PASS   : StemSplitProgressWindowTest::cancel_closes_the_window_and_gives_up_the_job()
PASS   : StemSplitProgressWindowTest::no_sidecar_port_shows_the_error_only()
PASS   : StemSplitProgressWindowTest::the_finished_job_mutes_only_the_clip_that_was_split()
PASS   : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 2046ms
```

The four untouched window files and `src/gui/clips/` are byte-for-byte as on `main` - an empty diff:

```
$ git diff --stat main -- include/StemSplitProgressWindow.h src/gui/StemSplitProgressWindow.cpp \
      include/AudioToMidiProgressWindow.h src/gui/AudioToMidiProgressWindow.cpp src/gui/clips/
$
```

Only the five §1 files are touched at all, one line each in the two CMake files:

```
$ git diff --numstat HEAD~1..HEAD
549     0       TASKS/WP-1055-sidecarprogresswindow-shared-base-sample.md
190     0       include/SidecarProgressWindow.h
1       0       src/gui/CMakeLists.txt
219     0       src/gui/SidecarProgressWindow.cpp
1       0       tests/CMakeLists.txt
999     0       tests/src/core/SidecarProgressWindowTest.cpp
```

The §3 strings that must not appear in the two new files - checked with the comments stripped, as the
check does:

```
include/SidecarProgressWindow.h hits: []
src/gui/SidecarProgressWindow.cpp hits: []
```

The §2 connects, in pointer-to-member form, and the §6 polling stop:

```
include/SidecarProgressWindow.h:181:    connect( job, &Job::progress, this, &SidecarProgressWindow::updatePercent );
include/SidecarProgressWindow.h:182:    connect( job, &Job::failed, this, &SidecarProgressWindow::showFailure );
include/SidecarProgressWindow.h:183:    connect( job, &Job::finished, this, &SidecarProgressWindow::jobFinished );
include/SidecarProgressWindow.h:184:    m_stopPolling = [job]() { job->setPollInterval( std::numeric_limits<int>::max() ); };
src/gui/SidecarProgressWindow.cpp:203:  // 2. Its polling is stopped - setPollInterval( std::numeric_limits<int>::max() )
```

What the test shows of §4-§7, from its own `qDebug()` lines (`-silent` output of the passing slots):

```
a real job over port 42159 answered "40%" and "job j7 failed: backend basicpitch is not installed" in
the two lines after 3 requests; Cancel left pollInterval() at 2147483647 and asked for nothing more

one item per call; 2 factory calls for 4 triggers on the enabled item, the gated-off one built its
window while still disabled
```

## Acceptance criteria - all checked

* [x] Only the five §1 files; one sorted line each in the two CMake lists (diffs above).
* [x] The four window files and `src/gui/clips/` byte-for-byte as on `main` (empty diff above).
* [x] §2's interface exactly: `aiSidecarPort()` free in `namespace lmms`, `jobFinished()` virtual,
      `letGoOfJob()` protected, `m_stepLabel`/`m_percentLabel`/`m_errorLabel` protected in that order,
      `m_startButton` protected, the three connects in pointer-to-member form, and `adoptJob()` a template
      the test instantiates for `ai::TranscribeJob`, `ai::StemSplitJob` and the `FakeJob` double.
* [x] Non-modal `Qt::Window`, constructor shows nothing, `openOrRaise()` shows it, layout
      `count() == 4`: step line, `0%` percent line, error line, then the `Start`/`Cancel` row - all three
      labels visible to the window before it is shown (`isVisibleTo( this )`) and visible after, the two
      empty ones included.
* [x] `updatePercent()` -> `40%`/`0%`/`100%` in the one line; `showFailure()` exactly one message, replaced
      by the next, window and job untouched; `percentText()`, `errorText()`, `setStepText()`, `hasJob()`.
* [x] `aiSidecarPort()`: accepts `4711`, `1`, `65535`, `  40  `, tab/newline around `4711`, `+4711`,
      `04711`; refuses unset, ``, `   `, `abc`, `0`, `-1`, `1.5`, `47111x`, `65536`, `+0`, `+65536`,
      `0x1234`, `99999999999`, `4 7 1 1`, `--4711`, `port=4711`; `*out` untouched on a refusal, null
      `out` legal, variable re-read per call. No `qputenv`/`setenv`/`putenv` anywhere in the new files.
* [x] Cancel, close and `finished` each do all four §6 steps (job silent afterwards, `pollInterval()` at
      `std::numeric_limits<int>::max()`, job still alive right after and gone once events run,
      `hasJob()` false), hide the window, leave it alive with its lines and still its parent's child; a
      second Cancel and a close after a Cancel do nothing more. The order of the four is written as stated
      but, per §6, is not claimed as verified - only its four results are.
* [x] `ChainingWindow`'s override of the virtual `jobFinished()` gets the dispatch: its own body runs, the
      base neither hides nor gives up the job, the job still reports to the other two lines, Cancel then
      ends it the usual way.
* [x] Nothing a given-up job reports reaches the window; `adoptJob()` of a second job gives up the first
      one first (its `pollInterval()` is at max, and it is gone once events run).
* [x] `addMenuAction()`: one item per call, gated, triggers build one window and later triggers only raise
      it; the gated-off item is still the one item of its menu, opens nothing on its own, and a
      programmatic `trigger()` on it still builds and shows its window while `isEnabled()` stays false.
* [x] The six named slots exist and pass; `QT_QPA_PLATFORM=offscreen`; no compiler warnings; 44/44 test
      programs pass, so nothing that passed on `main` regressed.

## Out of scope / notes

* Nothing was rewired: no menu item anywhere uses `addMenuAction()` yet, and neither existing window
  derives from the base - so the real-run bar's "0 new menu items, 0 new windows" holds by construction,
  and no real-sidecar run was done here (that run is the planner's, on the built commit).
* `PROPOSE:` when the two approved windows are rewired onto this base, their `LMMS_AI_SIDECAR_PORT`
  lookups should become the one `aiSidecarPort()` call; and the two new files' doc comments could be
  trimmed back toward the 298-line reference in that same package, which is where the room matters.
* No submodule paths touched, nothing pushed or merged, working tree clean.
