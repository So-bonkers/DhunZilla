---
id: WP-1068
title: "AudioToMidiProgressWindow on the shared sidecar window - the transcription window keeps only its job, its menu item and its one question"
phase: B
status: ready
depends_on: [WP-1033, WP-1055, WP-1012]
estimate_agent_hours: 0.75
human_review: none
touches: [include/SidecarProgressWindow.h, src/gui/SidecarProgressWindow.cpp, include/AudioToMidiProgressWindow.h, src/gui/AudioToMidiProgressWindow.cpp]
---

## Context - why this exists

WP-1055 put the rules every AI sidecar job window of this house shares into
`SidecarProgressWindow` (`include/SidecarProgressWindow.h`, `src/gui/SidecarProgressWindow.cpp`): its lines
and how their text is written, its `Start`/`Cancel` row, the one way a job is adopted and let go of
(`adoptJob()` / `letGoOfJob()`, always through `deleteLater()`), `openOrRaise()`, and this machine's
`aiSidecarPort()` rule. Nothing on `main` uses that base yet. `AudioToMidiProgressWindow` (WP-1033) is the
window with the fewest rules of its own, so it is the first one rebuilt on it: today it carries its own copy
of the two lines, the Cancel button, `updatePercent()`, `showFailure()`, `jobFinished()`, `cancel()`,
`closeEvent()`, `letGoOfJob()`, its own `m_job` and its own parse of `LMMS_AI_SIDECAR_PORT`.

Read the base first - it is already reviewed and approved, and its own test
(`tests/src/core/SidecarProgressWindowTest.cpp`) stays exactly as it is. What is left to the transcription
window after this package is its `ai::TranscribeJob`, its `Audio to MIDI` menu item and the one error line it
answers when there is no sidecar to talk to.

**The one thing the base cannot do today** is build the shape this window has: its public constructor always
builds the three lines plus the `Start`/`Cancel` row in a nested `QHBoxLayout`. A window whose job is started
from a menu item and which has no steps to announce shows the percent line, the error line and one Cancel
button, flat in the layout. So the base learns a second, smaller **form**, and the public constructor's shape
is left exactly as it is; that is the only change to the base, and the whole point of the package is that the
window then writes none of its own copies.

## Spec - normative (this task file is the contract)

### 1. Files - exactly these four, plus this task file
- `include/SidecarProgressWindow.h` - the new protected form (§2).
- `src/gui/SidecarProgressWindow.cpp` - the two forms, and the step-line guard (§2).
- `include/AudioToMidiProgressWindow.h` - the window on the base (§3).
- `src/gui/AudioToMidiProgressWindow.cpp` - the job, the menu item, the port question (§3, §4).

No other file changes: no `CMakeLists.txt` (no file is added or removed), no test file at all -
`tests/src/core/AudioToMidiProgressWindowTest.cpp` and `tests/src/core/SidecarProgressWindowTest.cpp` are run
exactly as they stand - and nothing in `SampleClipView`, `StemSplitProgressWindow`, `TranscribeJob` or the
engine. The call site stays `AudioToMidiProgressWindow::addAudioToMidiAction(cm, m_clip, this);`.

Size: the reference diff is 95 added and 155 removed lines over those four files - **60 source lines fewer**.
Your diff over the four files has to come out net negative as well.

### 2. The base learns a second form; its own shape does not move

Declare in the base's `protected:` section, exactly:

```cpp
	enum class Form { Full, CancelOnly };

	SidecarProgressWindow( const QString& title, QWidget* parent, Form form );
```

- The public constructor keeps its signature - `explicit SidecarProgressWindow( const QString& title,
  QWidget* parent = nullptr )` - and its shape: it builds `Form::Full`, and `Form::Full` is what WP-1055
  built - one `QVBoxLayout` holding the step line, the percent line and the error line, then one
  `QHBoxLayout` row with `tr( "Start" )` left of `tr( "Cancel" )`; `layout->count()` 4; `m_stepLabel` and
  `m_startButton` point at those two widgets. Do not change how any of that is built or worded.
- `Form::CancelOnly` builds, in the same one `QVBoxLayout` with the same `setContentsMargins(8, 8, 8, 8)`:
  the percent line (`0%`), the error line (empty) and one Cancel button `tr("Cancel")`, in that order, the
  button a **direct item of that layout** - no `QHBoxLayout` row. `layout->count()` is 3, the window holds
  exactly two `QLabel`s and exactly one `QPushButton`, both labels are `Qt::PlainText` and visible from the
  start, and the button's `clicked` goes to `cancel()`. `setWindowTitle( title )` and
  `setWindowFlags( Qt::Window )` as in the full form; the constructor shows nothing.
- In a `CancelOnly` window `m_stepLabel` and `m_startButton` stay null. `setStepText()` writes to the step
  line **only when there is one** and does nothing at all otherwise - no crash, no line appearing. No click
  in a `CancelOnly` window can ever emit `startRequested()`, because it has no Start.
- Nothing else in the base moves: `percentText()`, `errorText()`, `hasJob()`, `updatePercent()`,
  `showFailure()`, `jobFinished()`, `cancel()`, `closeEvent()`, `openOrRaise()`, `adoptJob()`,
  `letGoOfJob()`, `addMenuAction()` and the free `aiSidecarPort()` behave exactly as WP-1055 specifies, for
  both forms. A `CancelOnly` window adopts, polls-stops, lets go of and hides for its job exactly like a full
  one; `letGoOfJob()` still stops the polling and hands the job to `deleteLater()` only, and a second cancel
  or a close after a cancel still does nothing.

### 3. The window: what stays, and what is dropped

```cpp
class LMMS_EXPORT AudioToMidiProgressWindow : public SidecarProgressWindow
{
	Q_OBJECT

public:
	AudioToMidiProgressWindow( ai::TranscribeJob* job, QWidget* parent = nullptr );

	static void addAudioToMidiAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static AudioToMidiProgressWindow* startAudioToMidi( SampleClip* clip, QWidget* parent );
};
```

- The constructor's base initializer is `SidecarProgressWindow( tr( "Audio to MIDI" ), parent,
  Form::CancelOnly )`, and its whole body is `adoptJob( job )`. A null `job` stays legal: the window then only
  ever shows an error.
- The window declares and defines **none** of `percentText()`, `errorText()`, `hasJob()`, `updatePercent()`,
  `showFailure()`, `jobFinished()`, `cancel()`, `closeEvent()` or `letGoOfJob()`, and it owns **no members at
  all**: no `m_job`, no `m_percentLabel`, no `m_errorLabel`, no `m_cancelButton`. It builds no widget and no
  layout of its own, and it writes no line text itself - neither of its two files names `QLabel`,
  `QPushButton`, `QVBoxLayout`, `QHBoxLayout` or `setTextFormat`.
- It also stops re-implementing the base's machinery: in its two files there is no `qEnvironmentVariable`, no
  `setPollInterval`, no `std::numeric_limits`, no `deleteLater`, no `disconnect(`, no `"0%"` and no
  `%1%` - the base's slots and `adoptJob()` do all of it.
- What the user sees is byte-identical to WP-1033: window title `Audio to MIDI`, menu item `Audio to MIDI`,
  button `Cancel`, the percent line starting at `0%` and written as `<percent>%`, the error line empty until
  something failed, and no step line and no Start button in this window.

### 4. The menu item stays the window's own, with its own semantics

`addAudioToMidiAction( menu, clip, parent )`:
- a null `menu` is left alone and nothing is added;
- otherwise exactly one item, added with `menu->addAction( tr( "Audio to MIDI" ) )`, `setEnabled()` exactly
  when `StemSplitProgressWindow::canSplitStems( clip )` - the item is there even when it cannot be used - and
  adding it starts nothing;
- every trigger runs `startAudioToMidi( clip, parent )`: a trigger starts a job of its own and opens a window
  of its own. An existing window of that clip is never reused or raised.
  The shared `SidecarProgressWindow::addMenuAction()` is deliberately **not** used for this item: it keeps one
  window per item through a `QPointer` the caller owns, which would have to outlive a context menu that is
  rebuilt for every popup, and raising a window whose job was already cancelled is not what this item does
  today. Its rules are unchanged here.

### 5. Starting a transcription - the same steps, in this order

`startAudioToMidi( clip, parent )` does, in this order:
1. `StemSplitProgressWindow::canSplitStems( clip )`; when it is false - including a null `clip` - return
   `nullptr` without building a job, a window or anything else.
2. `PathUtil::toAbsolute( clip->sampleFile() )` - a clip keeps its sample file shortened (`prefix:path`); the
   sidecar wants the file itself.
3. `aiSidecarPort( &port )` (the base's free function, read again on every call and never kept; initialise
   `port` yourself, because on a refusal it is left exactly as it was). A port gives
   `new ai::TranscribeJob( port, audioFile )`, no port gives no job.
4. `new AudioToMidiProgressWindow( job, parent )`; with no job, `showFailure( tr( "no AI sidecar port set
   (LMMS_AI_SIDECAR_PORT)" ) )` - that exact line, unchanged.
5. `openOrRaise()` - on screen before the job is started, because the first request keeps processing events.
6. `job->start()` when there is a job; return the window. The job keeps its own `pollInterval()` (500) and
   its own `jobTimeout()` (300000); this window never touches either.

The job, not the window, is what adds the instrument track and the mixer channel its notes arrive in; the
window itself still changes nothing about the clip it was started for.

## Acceptance criteria
- [ ] `lz_build.sh "$PWD" --test` builds warning-free and every unit test passes.
- [ ] `tests/AudioToMidiProgressWindowTest` passes with the test file unchanged - paste its `Totals:` line
      (WP-1033's 6 slots) - and `tests/SidecarProgressWindowTest` passes unchanged as well - paste its
      `Totals:` line too. `git diff` shows neither test file touched.
- [ ] `git diff --stat` touches exactly the four files of §1 and comes out net negative in lines; paste it.
- [ ] Paste the output of `grep -c` (or `grep -n`) showing that `src/gui/AudioToMidiProgressWindow.cpp` and
      `include/AudioToMidiProgressWindow.h` contain none of: `letGoOfJob`, `qEnvironmentVariable`,
      `setPollInterval`, `deleteLater`, `QLabel`, `QPushButton`, `m_job`.
- [ ] In `src/gui/AudioToMidiProgressWindow.cpp`, `startAudioToMidi()` still reads in the order of §5 - the
      clip gate, the absolute sample file, the port, the window and its error line, `openOrRaise()`,
      `job->start()`.
- [ ] The base's own full shape is untouched: `include/SidecarProgressWindow.h` declares the protected
      `enum class Form { Full, CancelOnly };` and the protected
      `SidecarProgressWindow( const QString& title, QWidget* parent, Form form );`, and its public
      constructor still builds the three lines plus the Start/Cancel row.

## Out of scope - do NOT touch
- Any file except the four in §1 - in particular no `tests/`, no `CMakeLists.txt`, no
  `src/gui/clips/SampleClipView.cpp`, no `StemSplitProgressWindow` (its own rebuild is a later package), no
  `TranscribeJob`, no `SplitAndTranscribeWindow`.
- No new behaviour, string or widget: no step line in this window, no Start button, no new signals or slots,
  no change to any message, no reuse of `addMenuAction()` for this item (§4), no change to what the job adds
  to the song.
- No change to the full `Form::Full` shape, to `adoptJob()`/`letGoOfJob()`, to `aiSidecarPort()` or to any
  other rule of WP-1055.

## Git
- Branch `wp-1068-audiotomidi-shared-sidecar` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1068: AudioToMidiProgressWindow reuses the shared sidecar job window and its port rule`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1068-audiotomidiprogresswindow-shared-sidecar.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1068-audiotomidi-shared-sidecar` off the integration HEAD (`097cd58ae`), one commit,
nothing pushed or merged. Four files changed, exactly the four of §1, plus this task file.

### Build + every unit test (`lz_build.sh "$PWD" --test`)

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"; tail -4 "$B/lz_build.log"
/home/shubhankar_dgx/qwen-scratch/par/WP-1068-audiotomidiprogresswindow-shared-sidecar/build/lzb.7CF6WV
52/52 Test #51: TranscribeJobTest ................   Passed   20.24 sec

100% tests passed, 0 tests failed out of 52

Total Test time (real) =  33.21 sec
$ echo $?
0
```

Warning-free: no compiler warning in the build log, and none for the four touched files -

```
$ grep -c "warning:" $B/lz_build.log
0
$ grep -in "warning" $B/lz_build.log | grep -v "locale/" | head      # first (full) build log
(no output; the only "Warning:" lines in a build are the pre-existing
 lrelease "dropping duplicate messages" notes about data/locale/*.qm)
```

The rebuild recompiled exactly what the four files reach (`AudioToMidiProgressWindow.cpp.o`,
`SidecarProgressWindow.cpp.o`, `SplitAndTranscribeWindow.cpp.o`, `StemSplitProgressWindow.cpp.o`,
`SampleClipView.cpp.o`, the lmmsobjs mocs and the four window tests) - lines 224-230, 351, 414,
423, 436 of `$B/lz_build.log`.

### The two test binaries, test files unchanged

```
$ $B/tests/AudioToMidiProgressWindowTest | tail -3
PASS   : AudioToMidiProgressWindowTest::cleanupTestCase()
Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 15998ms
********* Finished testing of AudioToMidiProgressWindowTest *********
$ $B/tests/SidecarProgressWindowTest | tail -3
PASS   : SidecarProgressWindowTest::cleanupTestCase()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 1870ms
********* Finished testing of SidecarProgressWindowTest *********
```

WP-1033's six test slots plus `initTestCase`/`cleanupTestCase` are the 9; the base's own six plus
its `init`/`cleanup` are the 8. Both files were run exactly as they stand:

```
$ git status --porcelain
 M TASKS/WP-1068-audiotomidiprogresswindow-shared-sidecar.md
 M include/AudioToMidiProgressWindow.h
 M include/SidecarProgressWindow.h
 M src/gui/AudioToMidiProgressWindow.cpp
 M src/gui/SidecarProgressWindow.cpp
$ git diff --name-only -- tests/
(empty - no test file touched, and no CMakeLists.txt either)
```

### `git diff --stat` - four files, net negative

```
 include/AudioToMidiProgressWindow.h   |  66 ++++++++-----------
 include/SidecarProgressWindow.h       |  30 +++++++--
 src/gui/AudioToMidiProgressWindow.cpp | 118 +++++-----------------------------
 src/gui/SidecarProgressWindow.cpp     |  52 +++++++++++----
 4 files changed, 107 insertions(+), 159 deletions(-)
```

107 - 159 = **-52 source lines** (the reference diff is -60; the difference is comment lines in the
base describing the new form, so the code itself shrank a little more than that).

### The window writes none of its own copies

```
$ for t in letGoOfJob qEnvironmentVariable setPollInterval deleteLater QLabel QPushButton m_job; do
    printf '%-20s cpp=%s h=%s\n' "$t" \
      "$(grep -c -- "$t" src/gui/AudioToMidiProgressWindow.cpp)" \
      "$(grep -c -- "$t" include/AudioToMidiProgressWindow.h)"; done
letGoOfJob           cpp=0 h=0
qEnvironmentVariable cpp=0 h=0
setPollInterval      cpp=0 h=0
deleteLater          cpp=0 h=0
QLabel               cpp=0 h=0
QPushButton          cpp=0 h=0
m_job                cpp=0 h=0
```

and §3's second list is empty as well (`QVBoxLayout`, `QHBoxLayout`, `setTextFormat`,
`numeric_limits`, `disconnect(` all 0 in both files, and the strings `"0%"` / `%1%` do not occur
either). The class body is now the constructor plus the two statics; the constructor is
`SidecarProgressWindow( tr( "Audio to MIDI" ), parent, Form::CancelOnly )` with the whole body
`adoptJob( job );`.

### `startAudioToMidi()` still reads in the order of §5

```
AudioToMidiProgressWindow* AudioToMidiProgressWindow::startAudioToMidi(
	SampleClip* clip, QWidget* parent)
{
	if (!StemSplitProgressWindow::canSplitStems(clip))     // 1. the clip gate
	{
		return nullptr;
	}
	const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());   // 2.

	int port = 0;                                         // 3. the port, read again
	ai::TranscribeJob* job = aiSidecarPort(&port)
		? new ai::TranscribeJob(port, audioFile)
		: nullptr;

	auto window = new AudioToMidiProgressWindow(job, parent);   // 4. the window ...
	if (!job)
	{
		window->showFailure(tr("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
	}
	window->openOrRaise();                                // 5. ... on screen first
	if (job)
	{
		job->start();                                     // 6. then the job starts
	}
	return window;
}
```

The job keeps its own `pollInterval()` (500) and `jobTimeout()` (300000) - the test asserts both
after `startAudioToMidi()` and passes. The menu item is still the window's own
(`menu->addAction( tr( "Audio to MIDI" ) )`, enabled exactly when `canSplitStems( clip )`, every
trigger starting its own job and window); the shared `addMenuAction()` is not used for it.

### The base's own full shape is untouched

```
$ grep -n "enum class Form\|Form form )\|explicit SidecarProgressWindow" include/SidecarProgressWindow.h
93:	explicit SidecarProgressWindow( const QString& title, QWidget* parent = nullptr );
143:	enum class Form { Full, CancelOnly };
155:	SidecarProgressWindow( const QString& title, QWidget* parent, Form form );
```

in `protected:` for 143 and 155. The public constructor delegates - `: SidecarProgressWindow(title,
parent, Form::Full)` (`src/gui/SidecarProgressWindow.cpp:63`) - and `Form::Full` is built exactly as
WP-1055 built it: three plain-text lines in one `QVBoxLayout` with `setContentsMargins(8, 8, 8, 8)`
and one `QHBoxLayout` row with `tr("Start")` left of `tr("Cancel")`, `m_stepLabel` and
`m_startButton` pointing at those widgets. `Form::CancelOnly` puts the `0%` line, the empty error
line and one `tr("Cancel")` button - the button a direct item of that layout - and leaves
`m_stepLabel`/`m_startButton` null; `setStepText()` writes only when there is a step line. The
first test slot of `SidecarProgressWindowTest` (3 lines, count 4, Start/Cancel row) and
`SplitAndTranscribeWindowTest` (its 8 items, two buttons) both still pass, so nothing of the full
form moved. `SplitAndTranscribeWindow` and `StemSplitProgressWindow` were not touched.

### Notes

- `Form` is the base's only new surface; nothing else in the base moved, and no string, signal or
  widget was added anywhere.
- No `PROPOSE:` note needed for this package. `StemSplitProgressWindow` still deletes the base's
  step line and Start button by hand (WP-1067); its own move to `Form::CancelOnly` is the later
  package the task file already names, and it is now a two-line change there.

