---
id: WP-1067
title: "StemSplitProgressWindow on the shared SidecarProgressWindow base - the same window and the same strings, without its own copies of the window rules"
phase: B
status:
ready
depends_on: [WP-1055]
estimate_agent_hours: 0.75
human_review: none
touches: [include/StemSplitProgressWindow.h, src/gui/StemSplitProgressWindow.cpp]
---

## Context - why this exists

WP-1055 put the rules every AI sidecar job window of this house shares into
`include/SidecarProgressWindow.h` + `src/gui/SidecarProgressWindow.cpp`: the `Qt::Window` flags that keep such a
window next to its parent and never modal, its three lines, the one-message rule on the error line, the
Start/Cancel row, `adoptJob()` and the one four-step way a job is let go of, the one menu-item helper
`addMenuAction()`, and this machine's port rule as the free function `lmms::aiSidecarPort( int* out )`. Nothing
uses that base yet: both job windows on `main` still carry their own copies.

`StemSplitProgressWindow` (WP-1012, WP-1034, WP-1035) is the one carrying the most duplicated code. Its two
files are 424 lines, and roughly 200 of them are window chrome, job let-go and port lookup that the base
already owns. This package rewires **that one window** onto the base and changes nothing the user sees. The
approved `tests/src/core/StemSplitProgressWindowTest.cpp` is the safety net: it is not yours to touch, and it
must pass exactly as it is.

Existing code this package reuses (read it first, do not reimplement it): `include/SidecarProgressWindow.h`
and `src/gui/SidecarProgressWindow.cpp` - its constructor, `adoptJob()`, `letGoOfJob()`, `updatePercent()`,
`showFailure()`, the virtual `jobFinished()`, `cancel()`, `closeEvent()`, the protected members `m_stepLabel`,
`m_percentLabel`, `m_errorLabel` and `m_startButton`, and `lmms::aiSidecarPort( int* out )`;
`tests/src/core/SidecarProgressWindowTest.cpp` for how the base is driven;
`include/StemSplitJob.h` for the job (`setJobTimeout()`, `setPollInterval()`, `start()`); and
`tests/src/core/StemSplitProgressWindowTest.cpp` for every behaviour that must stay as it is.

**One thing the base builds that this window must not show.** The base gives every window of its kind a step
line and a `Start` button. The stem-split window has neither: its approved test counts **exactly two**
`QLabel`s and **exactly one** `QPushButton` (`Cancel`) in it, so the constructor destroys those two widgets of
the base again (§3). That is the only design decision in this package that is not forced by a line of the base;
the test forces it.

## Spec - normative (this task file is the contract)

LMMS style (tabs, braces as in the surrounding files), `namespace lmms::gui`, GPL headers as they are. No new
dependency, no threading, no network beyond the existing sidecar client, no new string anywhere.

### 1. Files (exactly these two, plus the task file; stage no others)

- `include/StemSplitProgressWindow.h` - modified: the class derives from the base, its own copies of the
  window rules are gone.
- `src/gui/StemSplitProgressWindow.cpp` - modified: the same.

Nothing else, and in particular these stay byte-for-byte as on `main`:
`tests/src/core/StemSplitProgressWindowTest.cpp`, `include/SidecarProgressWindow.h`,
`src/gui/SidecarProgressWindow.cpp`, `tests/src/core/SidecarProgressWindowTest.cpp`, `src/gui/CMakeLists.txt`,
`tests/CMakeLists.txt`, everything under `src/gui/clips/`, `include/AudioToMidiProgressWindow.h` and
`src/gui/AudioToMidiProgressWindow.cpp` (that file calls `StemSplitProgressWindow::canSplitStems( clip )`,
which stays exactly as it is). No build line is needed: both files are already in the lists.

**Size, for planning:** the reference of this package is **54 lines added and 181 deleted** in those two files
- `git diff` counting, blank and comment lines included - so the two files go from 424 lines to 297, **127
lines fewer**. The hidden check requires your diff to delete **at least 60 lines more** than it adds there.

### 2. The class - exact

```cpp
class LMMS_EXPORT StemSplitProgressWindow : public SidecarProgressWindow
{
	Q_OBJECT

public:
	StemSplitProgressWindow( ai::StemSplitJob* job, QWidget* parent = nullptr );

	static bool canSplitStems( SampleClip* clip );
	static void addSplitStemsAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static StemSplitProgressWindow* startStemSplit( SampleClip* clip, QWidget* parent );

public slots:
	void jobFinished( int tracks ) override;

private:
	QPointer<SampleClip> m_splitClip;
};
```

* The header includes `#include "SidecarProgressWindow.h"` and keeps `#include <QPointer>`; the include guard stays
  `LMMS_STEM_SPLIT_PROGRESS_WINDOW_H`; the class keeps `LMMS_EXPORT`; the three statics keep these exact
  signatures, because other code calls them.
* `void jobFinished( int tracks ) override;` is the only override, and it stays a public slot.
* The class declares **no signals of its own** - `startRequested()` is the base's signal and nothing in this
  window emits it (§3).
* `m_splitClip` stays the only member of this class. Neither file may declare or hold a copy of anything the
  base owns: no `m_percentLabel`, no `m_errorLabel`, no `m_cancelButton`, no `m_job`; no own `letGoOfJob`,
  no own `closeEvent`; no own `updatePercent`, `showFailure`, `cancel`, `percentText`, `errorText` or
  `hasJob` - those six are inherited from the base and used as they are.

### 3. The constructor - the base's window, minus two widgets

```cpp
StemSplitProgressWindow::StemSplitProgressWindow(ai::StemSplitJob* job, QWidget* parent)
	: SidecarProgressWindow(tr("Split stems"), parent)
{
	delete m_stepLabel;
	m_stepLabel = nullptr;
	delete m_startButton;
	m_startButton = nullptr;

	adoptJob(job);
}
```

* The title is the same `tr( "Split stems" )` as before, handed to the base. The base is what gives the window
  its `Qt::Window` flags, its non-modality, its parent, its lines and its buttons: `setWindowFlags`,
  `setWindowModality`, `QVBoxLayout`, `QHBoxLayout` and `QMessageBox` appear **nowhere** in the two files.
* `delete m_stepLabel;` and `delete m_startButton;`, and both members set to `nullptr`. Not `hide()`, not
  `setParent( nullptr )`, not `deleteLater()`: afterwards the window holds exactly two `QLabel`s - the percent
  line and the error line - and exactly one `QPushButton` whose text is `Cancel`, and its `layout()` holds
  exactly 3 items: the percent line, the error line, and the row holding that one button.
* `<QLabel>` and `<QPushButton>` are included in the `.cpp` on purpose: they must be complete types there.
  Measured with this tree's compiler: deleting through an incomplete type compiles with a
  `-Wdelete-incomplete` warning and runs no destructor, the box layout keeps a stale item, and the following
  `show()` crashes in `QWidgetItemV2::maximumSize()`. A warning-free build is part of done.
* `adoptJob( job )` (the base's template) is how the job is taken over: it becomes a child of the window and
  its three signals go to `updatePercent`, `showFailure` and - through the base's virtual slot - to this
  class' `jobFinished`. A null `job` leaves the window with no job at all. `hasJob()` is the base's answer.
* This window has no step line and no Start button, so `setStepText()` and `addMenuAction()` appear **nowhere**
  in the two files, and the inherited `startRequested()` is never emitted.

### 4. What the window shows - byte-identical, and now the base's

Everything the user sees stays exactly as the approved test describes it:

* the percent line starts at `0%` and one `updatePercent()` writes `<percent>%` into that one line in place -
  `40` -> `40%`, `100` -> `100%`; `percentText()` answers what is on screen;
* the error line is empty until something fails; `showFailure()` puts **exactly** the message there, unchanged,
  replacing an earlier one and never concatenating; a failure hides nothing, clears no percent and keeps the
  job;
* Cancel (its button), closing the window, and a finished job each do all four steps of the base's let-go: the
  window stops hearing the job, the job's polling is stopped so that its `pollInterval()` is
  `std::numeric_limits<int>::max()`, the job goes through `deleteLater()` - still alive right after the click,
  gone once deferred deletion has run - and `hasJob()` is false again. The window itself is hidden, alive,
  still a child of its parent, still holding its two lines; a second `cancel()`, or a close after a cancel,
  does nothing more.
* because that let-go is the base's, `letGoOfJob`, `disconnect`, `setPollInterval`, `deleteLater`,
  `numeric_limits`, `closeEvent` and `QCloseEvent` appear **nowhere** in the two files.

### 5. `startStemSplit()` - the same order, the same strings, the base's port rule

```cpp
	if (!canSplitStems(clip))
	{
		return nullptr;
	}

	const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());

	int port = 0;
	ai::StemSplitJob* job = aiSidecarPort(&port)
		? new ai::StemSplitJob(port, audioFile)
		: nullptr;

	auto window = new StemSplitProgressWindow(job, parent);
	window->m_splitClip = clip;
	if (!job)
	{
		window->showFailure(tr("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
	}

	window->show();
	if (job)
	{
		job->setJobTimeout(splitStemsJobTimeoutMs);
		job->start();
	}
	return window;
```

* The order is the rule, and it is checked: the **clip gate comes first**, then the port. A clip that cannot be
  split gets neither a window nor a job - with a usable port in the environment and without one.
* The port comes from the base: call `aiSidecarPort( &port )` (that is `lmms::aiSidecarPort( int* out )`). No
  own lookup: `qEnvironmentVariable`, `getenv`, `putenv` and `setenv` appear **nowhere** in the two files. The
  rule itself is WP-1055's and is unchanged by this package: `LMMS_AI_SIDECAR_PORT` is read again on every
  call and never kept, and only a whole number in 1..65535 is a port. Measured with this tree's Qt, what the
  window does with it: `4711`, `1`, `65535`, `  40  `, `+4711` and `04711` name a port; unset, `` (empty),
  `   `, `abc`, `0`, `-1`, `1.5`, `65536` and `47111x` name none.
* With no usable port: a window is still built, shown, visible, at `0%`, with **exactly**
  `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` on its error line and `hasJob()` false; nothing is asked
  anywhere and nothing is added to the song. With a port: the window has a job and its error line is empty.
* `constexpr int splitStemsJobTimeoutMs = 3600000;` stays the anonymous-namespace constant of this `.cpp`, still `3600000` (one hour,
  measured 2026-11-30: Demucs on the CPU needs more than 466 s for a 180 s song), set with `setJobTimeout()`
  **before** `start()`; the poll interval stays at the job's own default `500`.
* `window->show()` still happens before the job is started - the first request keeps processing events.
* `canSplitStems( clip )` keeps its body exactly: a clip that is not null, whose `sampleFile()` is not empty
  and whose `sampleLength()` is not 0. A clip with only sample data in memory has no file; a WAV of a handful
  of frames has `sampleLength()` 0; `nullptr` is false.

### 6. `jobFinished()` - the base's two steps, then the mute rule, unchanged

```cpp
void StemSplitProgressWindow::jobFinished(int tracks)
{
	SidecarProgressWindow::jobFinished(tracks);

	if (tracks >= 1 && m_splitClip != nullptr)
	{
		m_splitClip->setMuted(true);
	}
}
```

* Call the base's `SidecarProgressWindow::jobFinished( tracks )` - it does the let-go and the hide; do not
  write those two steps here.
* The mute happens **only when `tracks >= 1`**: `0` mutes nothing anywhere in the song, `1` already mutes. And
  only the one clip the split was started for: not its track, not another clip of that track, not the same
  sample file on another track, and nothing else of that clip (name, position, length, sample file, track,
  solo, auto-resize stay as they were).
* `m_splitClip` is set by `startStemSplit()` alone; a window built by hand knows no clip and mutes nothing,
  even around a job for that very sample file; a clip or track the user deleted meanwhile is null and leaves
  nothing to mute. `setMuted()` journals the old value itself, so one undo takes the mute back, a second
  finished job adds no second journal step, and a clip the user had muted is never toggled.

### 7. The menu item - unchanged, and deliberately **not** the base's helper

`addSplitStemsAction()` keeps what it does today: for a null `menu` it returns leaving nothing; otherwise
`menu->addAction( tr( "Split stems" ) )`, `setEnabled( canSplitStems( clip ) )` - the item is there even when
it cannot be used - and a `QAction::triggered` connect that calls `startStemSplit( clip, parent )`. Adding the item
starts nothing: no window, no job, nothing added to the song. **Every trigger starts a split of its own**, so a
second trigger builds a second window; the base's `addMenuAction()` is not used here, because it keeps one
window per item (a second trigger would raise the old window instead of splitting again) and needs a caller's
`QPointer` outliving the menu. The string `addMenuAction` therefore appears nowhere in the two files.

### 8. What must stay green

`StemSplitProgressWindowTest` passes with its file **unchanged** - all six of its slots - and
`SidecarProgressWindowTest` and every other test program that passed on `main` still passes. The build is
warning-free (`B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)`). Never
count how many test programs there are; only that none which passed before stops passing matters.

## Acceptance criteria

* [x] Only the two files of §1 are touched; the six paths listed there as unchanged are byte-for-byte as on
      `main`, and no build line was added.
* [x] `class LMMS_EXPORT StemSplitProgressWindow : public SidecarProgressWindow` with the interface of §2: the
      three statics unchanged, `void jobFinished( int tracks ) override;`, `m_splitClip` the only member, no
      signal declared, and no own copy of any of the base's members or functions listed in §2.
* [x] The constructor delegates to `SidecarProgressWindow( tr( "Split stems" ), parent )`, then destroys the
      base's step line and Start button and nulls both members, then `adoptJob( job )`; `<QLabel>` and
      `<QPushButton>` are included in the `.cpp`.
* [x] The window holds exactly two `QLabel`s (percent, error) and exactly one `QPushButton` reading `Cancel`,
      its `layout()` holds 3 items, both lines are visible while the window is closed (`isVisibleTo`) and once
      it is shown, and no string of §3's rejected list appears in the two files.
* [x] A job's `progress( 40 )` puts `40%` in the one percent line, and its `failed( "demucs is not running" )`
      puts exactly that on the error line while the window stays visible and keeps its job.
* [x] Cancel, closing and a finished job each do the four steps of §4 - polling stopped at
      `std::numeric_limits<int>::max()`, the job alive until deferred deletion has run, `hasJob()` false - and
      leave the window hidden, alive and still its parent's child; a second cancel does nothing more.
* [x] `startStemSplit()` asks `canSplitStems( clip )` before the port: `nullptr`, an empty clip and a clip whose
      file holds 8 frames give `nullptr` with the port set to `4711` and with it unset; nothing is added to the
      song.
* [x] The port comes from `aiSidecarPort( &port )`; with `4711`, `1`, `65535`, `  40  `, `+4711` and `04711` the
      window opens with a job and an empty error line, and with unset, ``, `   `, `abc`, `0`, `-1`, `1.5`,
      `65536`, `47111x` it opens visible at `0%` with exactly
      `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` and no job; the variable is read again on every call, so
      a second `startStemSplit()` after the value changes behaves differently.
* [x] The started job reports `jobTimeout()` 3600000 and `pollInterval()` 500; a job nobody started through
      `startStemSplit()` still reports the class defaults 300000 and 500.
* [x] `jobFinished( 0 )` mutes nothing; `jobFinished( 1 )` mutes only the clip `startStemSplit()` was called
      with; a hand-built window mutes nothing; one undo takes the mute back and a second finished adds no
      second step.
* [x] `addSplitStemsAction()` adds exactly one item labelled `Split stems`, enabled exactly for a clip that can
      be split (and for `nullptr`, an empty clip, a memory-only clip and an 8-frame file it is there and
      disabled), leaves a null menu alone, starts nothing when added, and two triggers build two windows.
* [x] The diff deletes at least 60 lines more than it adds in those two files (the reference: 54 added,
      181 deleted).
* [x] `StemSplitProgressWindowTest` and `SidecarProgressWindowTest` pass with their files unchanged, every other
      test program still passes, and the build has 0 warnings.

## Out of scope - do NOT touch

* `tests/src/core/StemSplitProgressWindowTest.cpp` - not one character; no other test file; nothing in
  `src/gui/CMakeLists.txt` or `tests/CMakeLists.txt`.
* `include/SidecarProgressWindow.h` and `src/gui/SidecarProgressWindow.cpp` - the base is not extended, not
  parameterised and not "fixed" for this window; if you think it needs something, write a `PROPOSE:` note in
  the handoff report instead.
* `AudioToMidiProgressWindow` (its own package rewires it), `src/gui/clips/`, the menu itself, `SampleClip`,
  `StemSplitJob`, `AiSidecarClient`, any job or HTTP code.
* Any change of behaviour: no new string, no step line, no Start button, no chained job, no gate change, no
  new window rule, no translation catalogue, no progress bar widget.
* Using `SidecarProgressWindow::addMenuAction()` for the stem menu (§7).

## Real-run bar

Gate needs-run (this is the user's "Split stems" path). The planner runs the built commit; not the agent's
job. This package changes no behaviour, so the run is a no-regression run:

* Set: `LMMS_AI_SIDECAR_PORT` to the running real sidecar; one sample track with one audio clip. The audio is
  the 5 smallest files of the 23 WTC preludes - the hold-out set, held back from every draft and fixture -
  each used at its **own sample rate**, never converted first.
* Bar, on 5 of 5 clips: the sample clip's context menu has exactly the approved items and its "Split stems"
  item is enabled; one window opens, non-modal, with the two lines and the `Cancel` button and nothing else -
  **no step line and no `Start` button**, the same 2 labels and 1 button as before this change; it shows the
  sidecar's percent climbing above `0%`, hides when the job ends, and the song gains the stem tracks it always
  did while the clip that was split is muted; 0 new menu items and 0 changed strings anywhere.
* And on `wp-1067-stem-split-window-on-the-shared-base`: `StemSplitProgressWindowTest` and
  `SidecarProgressWindowTest` pass with their files unchanged - **0** changed lines in those four files - and
  the two files of §1 are 127 lines shorter than on `main`.

## Git

* Branch `wp-1067-stem-split-window-on-the-shared-base` from the current HEAD (the integration base: do not switch to main first).
* One commit; message:
  `WP-1067: StemSplitProgressWindow on the shared SidecarProgressWindow base - the same window, 127 lines shorter`
* Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1067-stemsplitprogresswindow-shared-sidecarpr.md`
  with the handoff filled.
* Do not push or merge. Do not commit anything under a submodule path.

---
## Handoff report - completed by the agent

Branch `wp-1067-stem-split-window-on-the-shared-base` from the integration HEAD
(`7abb1daa3`), one commit, `include/StemSplitProgressWindow.h` +
`src/gui/StemSplitProgressWindow.cpp` + this task file. Nothing pushed, nothing merged.

### What was done

The window now derives from `SidecarProgressWindow`: the title goes to the base, the base
builds the window flags, the lines and the Start/Cancel row, `adoptJob()` takes the job,
and the base's `letGoOfJob()` behind `cancel()`, `closeEvent()` and `jobFinished()` is the
one way the job is given up. The constructor destroys the base's step line and Start
button and nulls both members, which leaves the two `QLabel`s and the one `Cancel`
`QPushButton` this window has always shown. The port comes from `aiSidecarPort( &port )`;
`splitStemsJobTimeoutMs`, `canSplitStems()`, `addSplitStemsAction()` (still its own item,
one window per trigger) and the mute rule in `jobFinished()` are unchanged.

### Acceptance criteria, with the commands and their real output

**1. Only the two files of §1 are touched; the listed paths are byte-for-byte as on `main`; no build line.**

```
$ git diff --name-only main
include/StemSplitProgressWindow.h
src/gui/StemSplitProgressWindow.cpp

$ for f in include/SidecarProgressWindow.h src/gui/SidecarProgressWindow.cpp \
      tests/src/core/SidecarProgressWindowTest.cpp \
      tests/src/core/StemSplitProgressWindowTest.cpp src/gui/CMakeLists.txt \
      tests/CMakeLists.txt include/AudioToMidiProgressWindow.h \
      src/gui/AudioToMidiProgressWindow.cpp src/gui/clips; do
      echo "$f: $(git diff --stat main -- $f | wc -l) changed, main md5 $(git show main:$f 2>/dev/null | md5sum | cut -d' ' -f1)"; done
include/SidecarProgressWindow.h: 0 changed, main md5 62719dd9ccf08a6034a0ded363a1214f
src/gui/SidecarProgressWindow.cpp: 0 changed, main md5 f9fe2ecfa10f910854ffe3814e77eb1f
tests/src/core/SidecarProgressWindowTest.cpp: 0 changed, main md5 606578157c47842e894dd4a1252477c0
tests/src/core/StemSplitProgressWindowTest.cpp: 0 changed, main md5 606957a6381ec9d3d2b9cfb7cbc763d1
src/gui/CMakeLists.txt: 0 changed, main md5 b5c2b0af21b10bb1967b7ed3f5cb46f0
tests/CMakeLists.txt: 0 changed, main md5 7d2dfabb583a2b272f8cde1de2e6c61c
include/AudioToMidiProgressWindow.h: 0 changed, main md5 d20f551becd465410b107ca4e4381fbd
src/gui/AudioToMidiProgressWindow.cpp: 0 changed, main md5 e2082f57d7ad70b5ffb4ce08636da2c0
src/gui/clips: 0 changed, main md5 24843985b36dd431270b48972bb56004
```

**2-3. The class of §2 and the constructor of §3**, and the strings the spec rejects:

```
$ grep -n "class LMMS_EXPORT StemSplitProgressWindow" include/StemSplitProgressWindow.h
79:class LMMS_EXPORT StemSplitProgressWindow : public SidecarProgressWindow
$ sed -n '/^StemSplitProgressWindow::StemSplitProgressWindow/,/^}/p' src/gui/StemSplitProgressWindow.cpp
StemSplitProgressWindow::StemSplitProgressWindow(ai::StemSplitJob* job, QWidget* parent)
	: SidecarProgressWindow(tr("Split stems"), parent)
{
	...
	delete m_stepLabel;
	m_stepLabel = nullptr;
	delete m_startButton;
	m_startButton = nullptr;

	adoptJob(job);
}
$ grep -n "include <QLabel>\|include <QPushButton>" src/gui/StemSplitProgressWindow.cpp
29:#include <QLabel>
31:#include <QPushButton>

$ for f in include/StemSplitProgressWindow.h src/gui/StemSplitProgressWindow.cpp; do
      echo "== $f"; grep -n "setWindowFlags\|setWindowModality\|QVBoxLayout\|QHBoxLayout\|QMessageBox\|setStepText\|addMenuAction\|startRequested\|letGoOfJob\|disconnect\|setPollInterval\|deleteLater\|numeric_limits\|closeEvent\|QCloseEvent\|qEnvironmentVariable\|getenv\|putenv\|setenv" "$f" || echo "  (none)"; done
== include/StemSplitProgressWindow.h
  (none)
== src/gui/StemSplitProgressWindow.cpp
  (none)
```

The header declares the three statics with their old signatures, `void jobFinished( int
tracks ) override;` as its only override and its only slot, no `signals:` section at all,
and `m_splitClip` as its only member - `git diff` shows the old `percentText`, `errorText`,
`hasJob`, `updatePercent`, `showFailure`, `cancel`, `closeEvent`, `letGoOfJob` and the four
old members gone from both files.

**4. Exactly two labels, one `Cancel` button, a 3-item layout, both lines visible closed
and open.** That is what the untouched `StemSplitProgressWindowTest` compares
(`labels.count() == 2`, `buttons.count() == 1` with text `Cancel`), and it was additionally
confirmed with a scratch program built against this tree and deleted again afterwards
(nothing of it is in the commit - `git status` is clean):

```
QDEBUG : WP1067ScratchTest::shape_of_the_window() closed window: 2 labels, 1 button "Cancel", layout holds 3 items
PASS   : WP1067ScratchTest::shape_of_the_window()      # + isVisibleTo(window) on both lines while closed and after show()
```

Deleting through the base's `QLabel*`/`QPushButton*` members compiles with
`-Wdelete-incomplete` and crashes in `QWidgetItemV2::maximumSize()` unless the types are
complete, so both headers are included in the `.cpp` on purpose. The build has no such
warning (§11).

**5-6. Percent, error, and the four-step let-go** - from the untouched test, run against the
new window:

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ export QT_QPA_PLATFORM=offscreen
$ $B/tests/StemSplitProgressWindowTest
PASS   : StemSplitProgressWindowTest::window_shows_percent_and_error_from_the_job()   # progress(40) -> "40%", failed(...) -> exactly that, window visible, hasJob() still true
PASS   : StemSplitProgressWindowTest::cancel_closes_the_window_and_gives_up_the_job() # button click and close(): pollInterval() == std::numeric_limits<int>::max(), job alive until DeferredDelete, hasJob() false, window hidden and still parentWidget() == &parent, second cancel() does nothing
PASS   : StemSplitProgressWindowTest::no_sidecar_port_shows_the_error_only()
PASS   : StemSplitProgressWindowTest::the_finished_job_mutes_only_the_clip_that_was_split()
PASS   : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 1589ms
```

**7. Clip gate before the port; the port from `aiSidecarPort( &port )`, read again every
call.** The gate and the eight values of the approved test are in the run above; the values
of §5 that that test does not name (`+4711`, `04711`, "read again on a second call") were
covered by the same scratch program:

```
PASS   : WP1067ScratchTest::the_port_table()
QDEBUG : WP1067ScratchTest::the_port_table() read again: 4711 -> job yes, unset -> job none
```

i.e. `4711`, `1`, `65535`, `  40  `, `+4711`, `04711` each gave `hasJob()` true and an empty
error line, and unset, ``, `   `, `abc`, `0`, `-1`, `1.5`, `65536`, `47111x` each gave a
visible window at `0%` with exactly `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` and
`hasJob()` false.

**8. The started job's timeout and poll interval** (same test, its own `qDebug`):

```
QDEBUG : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout() the started job: jobTimeout() 3600000, pollInterval() 500, running() true
QDEBUG : StemSplitProgressWindowTest::the_split_stems_job_gets_a_one_hour_timeout() a job by hand: jobTimeout() 300000, pollInterval() 500
```

**9. `jobFinished()` - base first, then the mute rule** (same test):

```
QDEBUG : StemSplitProgressWindowTest::the_finished_job_mutes_only_the_clip_that_was_split() of 10 clips in the song: jobFinished(0) left 0 muted, jobFinished(1) left 1 muted (the split clip; its track and both other clips unmuted), one undo back to 0 muted
```

**10. The menu item, one window per trigger** - the enabled/disabled table is the first slot
of the test above; two triggers were checked in the scratch program:

```
QDEBUG : WP1067ScratchTest::two_triggers_two_windows() two triggers: 2 windows
PASS   : WP1067ScratchTest::two_triggers_two_windows()   # + exactly one item "Split stems", enabled, and 0 tracks added by adding it
```

**11. Size, build, and all tests.**

```
$ git diff --numstat main
13	39	include/StemSplitProgressWindow.h
25	138	src/gui/StemSplitProgressWindow.cpp
$ wc -l include/StemSplitProgressWindow.h src/gui/StemSplitProgressWindow.cpp
  115 include/StemSplitProgressWindow.h
  170 src/gui/StemSplitProgressWindow.cpp
  285 total
```

38 added, 177 deleted - **139 more deleted than added** (needed: 60), and 424 → 285 lines,
**139 shorter** than on `main`; the §1 reference was 54/181 and 127.

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "compiler warnings: $(grep -c 'warning:' $B/lz_build.log)"
compiler warnings: 0
$ grep -E "tests passed|tests failed" $B/lz_build.log
100% tests passed, 0 tests failed out of 52
$ ctest --test-dir $B/tests -R "StemSplitProgressWindowTest|SidecarProgressWindowTest" --output-on-failure
1/2 Test #39: SidecarProgressWindowTest ........   Passed    1.90 sec
2/2 Test #49: StemSplitProgressWindowTest ......   Passed    2.09 sec
100% tests passed, 0 tests failed out of 2
```

The build log's only lines matching `Warning` are the two pre-existing `lrelease` messages
about duplicate messages in `data/locale/bs.qm` and `data/locale/sr.qm`, also on `main`.

### Notes

* The base needed nothing for this window, so there is no `PROPOSE:` note: the step line
  and the Start button are deleted again in the derived constructor, exactly as §3 says, and
  every other member and function of the base was used as it is.
* The real-run bar is the planner's (needs the running sidecar); nothing here changes
  behaviour, strings or menu items.
