---
id: WP-1012
title: "Split stems" in a sample clip's context menu - the job's small non-modal progress window
phase: B
status: ready
depends_on: [WP-1011, WP-1025, WP-1026]
estimate_agent_hours: 1
human_review: none
touches: [include/StemSplitProgressWindow.h, src/gui/StemSplitProgressWindow.cpp, src/gui/clips/SampleClipView.cpp, src/gui/CMakeLists.txt, tests/src/core/StemSplitProgressWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
This is step 2 of the milestone "Split stems in the GUI" (`dz/docs/PLAN.md`, phase B: "right-click audio clip ->
'Split stems' -> background job -> tracks appear"). `ai::StemSplitJob` (WP-1011, already on `main`) does the whole
job: it submits the separate task to the sidecar, polls it, reports `progress(int percent)`, `failed(const QString&)`
and `finished(int tracks)`, and puts the stems into the song itself through `loadStemBundle()`/`addStemTracks()` -
appending new sample tracks and leaving everything that is already there alone. What is missing is the user's half:
reaching that job from a clip in the track editor, and seeing - while it runs - how far it has got, with a way out.
This package is that thin visible layer: one context-menu item and one small non-modal window. It contains **no** job
logic, no HTTP, no importing: it starts a `StemSplitJob`, shows what the job reports, and stops listening when the
user says so.

Existing code this package reuses (read it first, do not reimplement it): `include/StemSplitJob.h` (the constructor
takes the sidecar port and the audio file; `start()` arms the job; the three signals above; `setPollInterval()`);
`include/SampleClip.h` (`sampleFile()` - note that a clip stores the path in a *shortened* `prefix:path` form, so the
sidecar only understands it after `PathUtil::toAbsolute()`, and `sampleLength()`); `src/gui/clips/SampleClipView.cpp`
(`constructContextMenu()` - the menu you add one item to); the fake-sidecar set-up and the WAV/stems.json fixtures of
`tests/src/core/StemSplitJobTest.cpp`; the engine set-up of `tests/src/tracks/AutomationTrackTest.cpp`
(`Engine::init(true)` / `Engine::destroy()`).

## Spec - normative
Everything is in namespace `lmms::gui`, LMMS style (tabs, braces of the surrounding files). No new dependency.

### 1. Files and build lines
New: `include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`,
`tests/src/core/StemSplitProgressWindowTest.cpp`. Modified: `src/gui/clips/SampleClipView.cpp`, `src/gui/CMakeLists.txt`,
`tests/CMakeLists.txt`. Nothing else, and no file in `plugins/` or a submodule directory.

`src/gui/CMakeLists.txt` gets exactly one new line inside the existing source list, in the list's own sorted position:

```
	gui/StemSplitProgressWindow.cpp
```

`tests/CMakeLists.txt` gets exactly one new line inside `set(LMMS_TESTS`, also sorted:

```
	src/core/StemSplitProgressWindowTest.cpp
```

Both lists stay otherwise untouched: no line of either list may be removed or reworded.

### 2. The header: this interface, these names
`include/StemSplitProgressWindow.h` - include guard `LMMS_STEM_SPLIT_PROGRESS_WINDOW_H`, the class inside
`namespace lmms { namespace gui { ... } }`, declared as
`LMMS_EXPORT StemSplitProgressWindow : public QWidget` with `Q_OBJECT`. Forward-declare `SampleClip` and
`ai::StemSplitJob`; **forward-declare the Qt classes (`QMenu`, `QLabel`, `QPushButton`) outside `namespace lmms`** -
inside it they would shadow the real ones and unrelated translation units fail to build.

```cpp
	StemSplitProgressWindow( ai::StemSplitJob* job, QWidget* parent = nullptr );

	QString percentText() const;
	QString errorText() const;
	bool hasJob() const;

	static bool canSplitStems( SampleClip* clip );
	static void addSplitStemsAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static StemSplitProgressWindow* startStemSplit( SampleClip* clip, QWidget* parent );

public slots:
	void updatePercent( int percent );
	void showFailure( const QString& error );
	void jobFinished();
	void cancel();
```

The constructor takes ownership of `job` (it becomes a child of the window); `job == nullptr` is legal - the window
then only shows an error. `parent` is an ordinary `QWidget` parent; the window is still its own window
(`Qt::Window`), and it is **never modal**: no `setWindowModality()`, no `exec()`, no `QMessageBox`.

`hasJob()` is true from a constructor call with a non-null `job` until `cancel()`, closing the window or
`jobFinished()`; a `failed` never changes it. A window constructed with `job == nullptr` has it false from the start.

**The window never destroys itself.** Never set `Qt::WA_DeleteOnClose`, never `delete` or `deleteLater()` the window
itself, no `qApp->quit()`. After `finished`, after Cancel or after closing, the window object is still alive and
**hidden** (`isVisible()` false) and still a child of `parent` (or of the caller, when `parent` is null); only the
job is ever scheduled for deletion (rule 7). `close()` returns true.

### 3. Which clips the item is enabled for
`canSplitStems( clip )` is true **only** when `clip != nullptr`, `clip->sampleFile()` is not empty **and**
`clip->sampleLength() != 0`. A clip that carries sample data only in memory (no file) is false: there is no file for
the sidecar to read. A clip that does have a sample file whose audio is empty (`sampleLength()` is 0 - a WAV with a
handful of frames is such a clip) is false as well: there is nothing to split. A null clip is false. All three
boundaries are separate: a clip must pass every one of them.

`addSplitStemsAction( menu, clip, parent )` adds one item to `menu` with the text `Split stems`. **Triggering that
item calls `startStemSplit( clip, parent )`** - that is all the item does. Adding the item has no other side effect:
until the item is triggered there is no job, no window and no request, and the window that a trigger creates is a
child of `parent`. (A null `menu` returns without touching anything.) The item is enabled exactly when
`canSplitStems( clip )` is true - it is still *added* when it is false, so the user sees that the action exists.

### 4. Starting the job: this order
`startStemSplit( clip, parent )`:
1. `canSplitStems( clip )` is false -> return `nullptr`, nothing at all happens (no window, no job, no request).
2. Resolve the audio file once as `PathUtil::toAbsolute( clip->sampleFile() )` (include `"PathUtil.h"`) - the clip's
   own `sampleFile()` is the shortened form and means nothing to the sidecar.
3. Read the sidecar port from the environment variable `LMMS_AI_SIDECAR_PORT` **at this moment** (never cached):
   the value is trimmed and parsed as an `int`; it must be between 1 and 65535. Anything else - unset, empty, only
   blanks, `abc`, `0`, `-1`, `65536`, `47111x`, `1.5` - counts as "no port".
4. With a port: `new ai::StemSplitJob( port, audioFile )` with its default settings (change neither the poll interval
   nor the timeout). Without one: no job at all.
5. Create the window (with the job, `nullptr` if there is none) and, if there is no job, put the error text of rule 6
   into it. **Show the window before the job is started** - the first request runs a nested event loop, so the window
   must already be on screen when that happens.
6. `job->start()` (only when there is a job), then return the window pointer. The window is visible when
   `startStemSplit()` returns.

Nothing in this package starts a sidecar: `launchSidecar()`, `QProcess` and any threading
(`QThread`, `QtConcurrent`, `std::thread`) are forbidden here - the job is asynchronous by itself. The check searches the
code of the two new files (comments excluded) for these identifiers, so they must not appear at all, not even as part of
a longer name (`QProcessEnvironment`): read the port with `qgetenv()` or `qEnvironmentVariable()`.

### 5. What the window shows
Title `Split stems`. Three parts, in this order, each one a child widget of the window: a percent `QLabel`, an error
`QLabel`, a `QPushButton` with the text `Cancel`. Both labels are shown (`isVisible()` true) whenever the window is -
the error label too while its text is still empty (never hide it until something fails).
- There is **one** percent label and it is updated in place - never a new line per percent, so no old percent stays
  on screen. It starts as `0%` and after each `progress` becomes `"<percent>%"` - the number and `%` with no space,
  e.g. `40%`, `99%`, `100%`. `percentText()` returns exactly the `text()` of that label: what the user sees
  and what the getter says are the same string, so nothing may be kept only in a member while the label stays at
  `0%`.
- The error label is empty until something fails, then it shows exactly the message of `failed()`, unchanged
  (`errorText()` returns its `text()`). A failure keeps the window open and visible so the user can read it.
- The window edits nothing itself: it must not call `loadStemBundle`, `addStemTracks`, `submitJob`, `jobStatus`, or
  create a `SampleTrack` (none of these identifiers may appear in the `.cpp` at all outside comments, not even in an
  `#include`). The stems arrive through the job alone, which appends them.
- When `finished` arrives: the window lets go of the job exactly as in rule 7 (disconnected, poll interval raised,
  released with `deleteLater()`, never `delete`; a late `progress` or `failed` changes no line) and hides itself (`isVisible()` false - the object
  stays alive and keeps its parent, see rule 2); the new tracks are already in the song, and the clip that was split
  is left exactly as it was.

### 6. No port configured
With no usable port the window still opens - visibly, with the same layout and `0%` - and its error line is exactly:

```
no AI sidecar port set (LMMS_AI_SIDECAR_PORT)
```

That string is the literal in `src/gui/StemSplitProgressWindow.cpp` (inside `tr()`). No job is created, so nothing is
sent to any port, and no track appears.

### 7. Cancel, and closing the window
`cancel()` (the button) and closing the window (`closeEvent()`) behave identically:
- the window is hidden at once (`isVisible()` false) and `hasJob()` is false from that moment; the window object
  itself stays alive (rule 2);
- the job reports nothing to the window any more: disconnect the window from the job, so a late `progress`, `failed`
  or `finished` - however it arrives - changes no line and cannot re-show the window;
- the job never polls again: raise its poll interval to the largest value of its parameter type
  (`setPollInterval( std::numeric_limits<int>::max() )`) so no further status request is armed;
- the job is destroyed through `deleteLater()`, never `delete` - a request may still be in flight inside the client's
  own event loop. Immediately after Cancel/close the job object is therefore **still alive** (it can still be
  signalled; those signals reach nothing because of the previous bullet), and it is gone once the event loop has
  processed deferred deletions.
So after Cancel the sidecar gets at most the requests that were already on their way, and the window shows nothing new.

`cancel()` and closing hide the window **also when there is no job**: no port was configured, the job has `finished`, or
it is a second (third...) call, including after the job object has been deleted and the window was shown again. None of
these may crash. `cancel()` must therefore not return early when there is no job, and must never touch a job it has
already let go of.

Cancel or closing while a request is out (the job waits in a nested event loop, so the click arrives inside it) must not
crash, and the answer that comes later adds no track and changes no line. `StemSplitJob` itself is safe to destroy there
(WP-1025): nothing more than the steps above is needed, and no second layer of bookkeeping.

### 8. The clip's context menu
In `src/gui/clips/SampleClipView.cpp`: include `"StemSplitProgressWindow.h"` and, at the end of
`constructContextMenu( QMenu* cm )` (after a `cm->addSeparator()`), add the one and only call in that file:

```cpp
	StemSplitProgressWindow::addSplitStemsAction(cm, m_clip, this);
```

The clip is the view's own `m_clip` and the parent is `this`. `include/SampleClipView.h` is not touched.

### 9. The test
`tests/src/core/StemSplitProgressWindowTest.cpp` - QtTest: `class StemSplitProgressWindowTest : public QObject` with
`Q_OBJECT`, widget main `QTEST_MAIN(StemSplitProgressWindowTest)` (it shows real widgets;
`QT_QPA_PLATFORM=offscreen` is set by the build tool). Fixtures: a `QTemporaryDir` holding a small 16-bit PCM WAV written by hand (as in `StemSplitJobTest.cpp`) -
`setSampleFile()` throws for a path that does not exist, so never point a clip at a file you did not write.
Exactly these four slots, spelled like this:
- `can_split_stems_only_for_clips_with_a_file_sample` - file clip true; empty clip, memory-only clip, a clip whose
  file holds no audio (`sampleLength()` 0) and `nullptr` false; the menu item exists in every case and is enabled
  only for the file clip.
- `window_shows_percent_and_error_from_the_job` - a window with a real `ai::StemSplitJob`, visible and not modal,
  `0%` at first; a `progress` and a `failed` reached through the signals (emit them with
  `QMetaObject::invokeMethod`) change `percentText()` / `errorText()` **and the text of a visible child `QLabel` of
  the window**; after `finished` the window is hidden but still there (do not delete it yourself).
- `cancel_closes_the_window_and_gives_up_the_job` - clicking the `Cancel` button hides the window, `hasJob()` false,
  and nothing the job reports afterwards reaches the window; the job object is not deleted by the click itself (it
  would be with `deleteLater()` only once deferred deletion runs).
- `no_sidecar_port_shows_the_error_only` - with `LMMS_AI_SIDECAR_PORT` empty and `0`: the window opens with exactly
  that error text, no job, `0%`, no new track; with a clip that cannot be split, `startStemSplit()` returns `nullptr`.

The end-to-end path (a real sidecar, real tracks) is exercised by the acceptance check; your test does not need a fake
HTTP server.

## Acceptance criteria
Every one checked, with the commands and their output in the handoff report.
1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"` succeeds, its log has **0
   `warning:` lines**, and `cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8`
   reports 100% passed - including `StemSplitProgressWindowTest`.
2. The two CMake lists contain their new line exactly once, sorted, with nothing else changed.
3. The item `Split stems` appears in a sample clip's context menu and is disabled exactly for a clip with no sample
   file, an empty sample (`sampleLength()` 0) or sample data only in memory (criterion probed for `canSplitStems()`
   and the menu item).
4. Triggering that item - not only adding it - with `LMMS_AI_SIDECAR_PORT` set to a listening sidecar sends exactly
   one `POST /jobs` whose `params.audio_path` is the **absolute** path of the clip's sample file and opens one visible
   window that is a child of the `parent` given to `addSplitStemsAction()`; adding the item sends nothing and opens
   nothing.
5. The window is visible, non-modal, titled `Split stems`, starts at `0%`, and shows `"<n>%"` for the job's progress
   in a visible child `QLabel` of the window.
6. A done job appends its stem tracks, hides the window - the window object stays alive - and changes nothing about
   the clip that was split (same clip, same length, same file, same bytes).
7. A failed job leaves the window open with exactly the job's message in a visible error `QLabel`, keeps `hasJob()`
   true, and adds no track.
8. `Cancel` - and closing the window - hides it at once, `hasJob()` false, no further status request, and nothing new
   shown: a `progress`, `failed` or `finished` sent to the job afterwards changes no line. The window object is still
   there afterwards, and the job object is gone only once deferred deletion has been processed.
9. No usable `LMMS_AI_SIDECAR_PORT` (unset, empty, blanks, non-numeric, `0`, negative, `>65535`) opens the window with
   exactly `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)`, no job, no request, no track; `1`, `65535` and a number
   with surrounding blanks are accepted as ports.
10. A clip that cannot be split gets nothing at all: `startStemSplit()` returns `nullptr` and the sidecar sees no
    request even when the port is usable - and the same with no usable port: the clip gate is checked **before** the
    port, so such a clip never gets a window with the error of rule 6 in it.
11. No threading, no `QProcess`/`launchSidecar`, no modal call, and no importing/track-adding code in the new files.

## Out of scope
- Starting, stopping or configuring a sidecar; a settings entry for the port (the environment variable is the whole
  configuration for now). A `PROPOSE:` note in the handoff if you think it should change.
- Cancelling the split at the sidecar (`DELETE /jobs/...`): this package only stops *listening*.
- A global job panel, a job list, several splits at once, or any UI for jobs the user did not start here.
- Touching the original clip: no removing, muting, replacing or renaming it, and no "replace with stems" option.
- Anything at project-save time, no provenance record, no `.ai/` entries.
- Keyboard shortcuts, icons for the menu item, translations/catalogues.
- Unit tests that construct a `SampleClipView`/`SampleTrackView`: a widget test that builds a real track view
  crashes offscreen in this tree, so the menu wiring is verified at the level of `addSplitStemsAction()` instead. Do
  not fight that; note it in the handoff if you hit it.

## Git
- Branch `wp-1012-split-stems-context-menu` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1012: "Split stems" in the sample clip menu with a non-modal progress window`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1012-split-stems-context-menu.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What changed
* `include/StemSplitProgressWindow.h` (new) - the interface of section 2 verbatim, include guard
  `LMMS_STEM_SPLIT_PROGRESS_WINDOW_H`, `LMMS_EXPORT StemSplitProgressWindow : public QWidget` with `Q_OBJECT` inside
  `namespace lmms { namespace gui {`, `SampleClip` and `ai::StemSplitJob` forward-declared inside the namespaces and
  `QLabel`/`QMenu`/`QPushButton` forward-declared **outside** `namespace lmms`.
* `src/gui/StemSplitProgressWindow.cpp` (new) - the window (title `Split stems`, `Qt::Window`, one percent `QLabel`
  starting at `0%`, one error `QLabel`, one `Cancel` `QPushButton`, both labels `Qt::PlainText` and both shown from the
  start), the three statics, and `letGoOfJob()` = `m_job->disconnect(this)` ->
  `m_job->setPollInterval(std::numeric_limits<int>::max())` -> `m_job->deleteLater()` -> `m_job = nullptr`, called from
  `cancel()`, `closeEvent()` (which then `accept()`s) and `jobFinished()`. The port is read per call with
  `qEnvironmentVariable("LMMS_AI_SIDECAR_PORT").trimmed()` and `QString::toInt(&ok)`, accepted only in 1..65535; the
  audio file is `PathUtil::toAbsolute(clip->sampleFile())`; the window is `show()`n **before** `job->start()`.
* `src/gui/clips/SampleClipView.cpp` - +5 lines: the include and, at the end of `constructContextMenu()` after a
  `cm->addSeparator()`, the single call `StemSplitProgressWindow::addSplitStemsAction(cm, m_clip, this);`.
  `include/SampleClipView.h` untouched.
* `src/gui/CMakeLists.txt`, `tests/CMakeLists.txt` - one new sorted line each.
* `tests/src/core/StemSplitProgressWindowTest.cpp` (new) - exactly the four slots of section 9, `QTEST_MAIN`,
  `Engine::init(true)`/`Engine::destroy()`, `QTemporaryDir` with hand-written 16-bit PCM WAVs.

### 1. Build warning-free, every unit test green
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/wp1012" | tail -1)
$ echo "warnings: $(grep -c 'warning:' "$B/lz_build.log")"
warnings: 0
$ cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8
...
29/30 Test #27: StemSplitJobTest .................   Passed   15.26 sec
30/30 Test  #3: AiSidecarClientTest ..............   Passed   15.97 sec

100% tests passed, 0 tests failed out of 30

Total Test time (real) =  15.97 sec
```
30 tests: the 29 that were there before plus `StemSplitProgressWindowTest` (ctest #28, `Passed`).

### 2. The two CMake lists
```
$ git diff -- tests/CMakeLists.txt src/gui/CMakeLists.txt
@@ -40,6 +40,7 @@ SET(LMMS_SRCS
 	gui/SideBarWidget.cpp
+	gui/StemSplitProgressWindow.cpp
 	gui/StringPairDrag.cpp
@@ -31,6 +31,7 @@ set(LMMS_TESTS
 	src/core/StemSplitJobTest.cpp
+	src/core/StemSplitProgressWindowTest.cpp
 	src/core/TimelineTest.cpp
$ grep -c StemSplitProgressWindow tests/CMakeLists.txt src/gui/CMakeLists.txt
tests/CMakeLists.txt:1
src/gui/CMakeLists.txt:1
```
One added line in each list, in the list's own sorted position, no line removed or reworded.

### The new test
```
$ "$B/tests/StemSplitProgressWindowTest"
PASS   : StemSplitProgressWindowTest::initTestCase()
PASS   : StemSplitProgressWindowTest::can_split_stems_only_for_clips_with_a_file_sample()
QDEBUG : ...::window_shows_percent_and_error_from_the_job() the window shows "100%" and "demucs is not running"
PASS   : StemSplitProgressWindowTest::window_shows_percent_and_error_from_the_job()
PASS   : StemSplitProgressWindowTest::cancel_closes_the_window_and_gives_up_the_job()
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "   ": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "abc": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "0": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "-1": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "65536": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "47111x": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "1.5": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() port "1" is a port: the window opened with a job and no error
QDEBUG : ...::no_sidecar_port_shows_the_error_only() port "65535" is a port: the window opened with a job and no error
QDEBUG : ...::no_sidecar_port_shows_the_error_only() port "  40  " is a port: the window opened with a job and no error
PASS   : StemSplitProgressWindowTest::no_sidecar_port_shows_the_error_only()
PASS   : StemSplitProgressWindowTest::cleanupTestCase()
Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 549ms
```

### 3. Which clips the item is enabled for
`can_split_stems_only_for_clips_with_a_file_sample` asserts `canSplitStems()` true only for the clip with a sample file
that carries audio, and false for the empty clip, the memory-only clip (`setSampleBuffer()` -> `sampleFile()` empty
while `sampleLength()` is not 0), the clip whose file holds 8 frames (`sampleLength()` 0, `sampleFile()` not empty) and
`nullptr`; for all five it looks the item up in the menu by its text `Split stems` - it is always there, enabled only
for the first. A null menu returns without touching anything.
The item is wired into the clip menu by the single call in `SampleClipView::constructContextMenu()` (diff above). As the
task's out-of-scope note says, a widget test that builds a real `SampleTrackView`/`SampleClipView` crashes offscreen in
this tree, so the wiring is verified at the `addSplitStemsAction()` level and by the call site, not by a menu of a real
clip view.

### The end-to-end checks (criteria 4, 6, 7, 8, 10)
These need a listening sidecar and real tracks, which the committed test deliberately does not contain (section 9:
"your test does not need a fake HTTP server"). They were run from a separate harness that is **not part of the commit**:
`<workspace>/par/scratch-wp1012/Wp1012AcceptanceTest.cpp`, built into the same build dir by temporarily adding one line
`../../scratch-wp1012/Wp1012AcceptanceTest.cpp` to `LMMS_TESTS` (that line is reverted again, see Scope). It drives the
same public entry points - `addSplitStemsAction()`, `action->trigger()`, `startStemSplit()` - against a
`QTcpServer` fake sidecar (the one from `StemSplitJobTest.cpp`) with a real 2-stem bundle on disk.
```
$ # with the one temporary LMMS_TESTS line in place
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --target Wp1012AcceptanceTest --out "$B" | tail -1
$ QT_QPA_PLATFORM=offscreen "$B/tests/Wp1012AcceptanceTest"
PASS   : Wp1012AcceptanceTest::initTestCase()
QDEBUG : ...::triggering_the_item_posts_once_with_an_absolute_path() clip sampleFile()="userladspa:tmp/Wp1012AcceptanceTest-LctDla/song.wav" -> params.audio_path="/tmp/Wp1012AcceptanceTest-LctDla/song.wav"
PASS   : Wp1012AcceptanceTest::triggering_the_item_posts_once_with_an_absolute_path()
QDEBUG : ...::a_done_job_adds_tracks_and_hides_the_window() the done job added 2 tracks (bass, drums) and hid the window; the clip kept length 22 and file userladspa:tmp/Wp1012AcceptanceTest-BDHIES/song.wav
PASS   : Wp1012AcceptanceTest::a_done_job_adds_tracks_and_hides_the_window()
QDEBUG : ...::a_failed_job_leaves_the_window_open() a failed job left the window open with "job j7 failed: model not downloaded"
PASS   : Wp1012AcceptanceTest::a_failed_job_leaves_the_window_open()
QDEBUG : ...::cancel_while_a_request_is_out_stops_everything() cancel mid-request: 1 request(s), 0 track(s) added, window at "0%" / ""
PASS   : Wp1012AcceptanceTest::cancel_while_a_request_is_out_stops_everything()
PASS   : Wp1012AcceptanceTest::cleanupTestCase()
Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 7747ms
```
What each of those slots asserts, per criterion:

4 - with `LMMS_AI_SIDECAR_PORT` set to the fake's port, `addSplitStemsAction()` + 300 ms of event processing sent 0
requests and opened 0 windows; `item->trigger()` opened exactly one visible `Split stems` window whose
`parentWidget()` is the `parent` handed to `addSplitStemsAction()`, non-modal, whose labels show `0%`, and sent exactly
one request: `POST /jobs HTTP/1.1` with `backend=demucs`, `task=separate` and `params` = `{"audio_path": ...}`, where
that value is `PathUtil::toAbsolute(audioFile)` - the absolute path, not the clip's own shortened
`userladspa:tmp/...` form. 200 ms later the count was still 1 (one POST, the poll comes after).
6 - with a `done` snapshot naming a real `stems.json`, the song gained exactly 2 sample tracks (`bass`, `drums`) and 2
mixer channels; the window is hidden, still the same object, still the parent's child, `hasJob()` false, error line
empty; and the clip that was split is the same object in the same track with the same `length()` and the same
`sampleFile()`, and the WAV's bytes are unchanged.
7 - with a `failed` snapshot, the window stayed visible with exactly `job j7 failed: model not downloaded` in a visible
child label, `hasJob()` still true, `0%`, exactly 2 requests, 0 new tracks and 0 new channels. Cancelling afterwards
still works.
8 - the Cancel click was armed before the event loop ever got to the submit, so it landed inside the client's nested
loop while the (800 ms-delayed) POST was still out: 1 request had been seen at click time, and after everything was
pumped out there was still exactly 1 request, 0 new tracks, 0 new channels, the lines still `0%` / empty and the window
still hidden. The committed slot additionally asserts `hasJob()` false, `pollInterval() ==
std::numeric_limits<int>::max()`, `percentText()`/`errorText()` unchanged after a later `progress`, `failed` and
`finished` are emitted on the job, the job still alive immediately after the click and gone once
`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` ran, and the window object still alive; the same
for `close()` (which returns true) instead of the button, and for a second `cancel()` with no job left.
10 - `trigger()` on an item for a clip with no sample file, and `startStemSplit()` for that clip and for `nullptr`,
returned nothing and opened nothing with a usable port set, the fake sidecar saw no further request, and the song gained
no track.

### 5. The window itself
Covered by `window_shows_percent_and_error_from_the_job`: `windowTitle() == "Split stems"`, `isWindow()` true,
`windowModality() == Qt::NonModal`, `isVisible()` true, `percentText()` `0%` before anything arrives; `progress(40)` and
`progress(100)` emitted through the job's signal (the slot name is a proxy, not a direct call) give `40%` and `100%`,
and the same strings are the `text()` of visible child `QLabel`s of the window - there are exactly 2 labels and both are
visible from the start, the error one while still empty. `percentText()`/`errorText()` return those labels' `text()`, so
what is shown and what the getters say are one and the same string.

### 9. The port matrix
Shown in the test output above: unset, `""`, `"   "`, `"abc"`, `"0"`, `"-1"`, `"65536"`, `"47111x"` and `"1.5"` all open
the window visibly with `0%` and exactly `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)`, `hasJob()` false, and no track
appears; `1`, `65535` and `"  40  "` are accepted as ports - the window opens with a job and an empty error line (those
jobs are given up before their first request could go out, so nothing is connected to anywhere).

### 11. Nothing forbidden in the new files
Comments stripped from the code, then searched:
```
include/StemSplitProgressWindow.h: forbidden-in-code=none self-delete-hits=none
src/gui/StemSplitProgressWindow.cpp: forbidden-in-code=none self-delete-hits=none
src/gui/clips/SampleClipView.cpp: forbidden-in-code=none self-delete-hits=none
   delete/deleteLater lines in the new .cpp: ['m_job->deleteLater();']
```
for `launchSidecar`, `QProcess` (also as part of a longer name), `QThread`, `QtConcurrent`, `std::thread`,
`setWindowModality`, `exec(`, `QMessageBox`, `Qt::WA_DeleteOnClose`, `qApp->quit`, `loadStemBundle`, `addStemTracks`,
`submitJob`, `jobStatus` and `SampleTrack`. The port is read with `qEnvironmentVariable()`; no thread, no process, no
modal call and no importing code appears, and the only `deleteLater()` is the job's.

### Smoke check
```
$ "$B/lmms" render data/projects/demos/Ashore.mmpz -f wav -o "$B/demo.wav"; echo "render exit=$?"
render exit=0
22377560 <worktree>/build/wp1012/demo.wav
```

### Scope
```
$ git status --porcelain
A  include/StemSplitProgressWindow.h
M  src/gui/CMakeLists.txt
A  src/gui/StemSplitProgressWindow.cpp
M  src/gui/clips/SampleClipView.cpp
M  tests/CMakeLists.txt
A  tests/src/core/StemSplitProgressWindowTest.cpp
?? TASKS/WP-1012-split-stems-context-menu.md
$ git diff --cached --numstat
125	0	include/StemSplitProgressWindow.h
1	0	src/gui/CMakeLists.txt
256	0	src/gui/StemSplitProgressWindow.cpp
5	0	src/gui/clips/SampleClipView.cpp
1	0	tests/CMakeLists.txt
504	0	tests/src/core/StemSplitProgressWindowTest.cpp
```
Exactly the six files of `touches:`; nothing under `plugins/` or in a submodule directory, no `include/SampleClipView.h`
change, and the one line the acceptance harness needed in `tests/CMakeLists.txt` is reverted (that list shows its one
`StemSplitProgressWindowTest.cpp` line only).

PROPOSE: the port stays an environment variable in this package, as specified. Two things worth deciding later, not
touched here: (a) a settings entry / `MainWindow` action for the sidecar port, so the user is not told to set an
environment variable when `Split stems` answers `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)`; (b) a
`StemSplitJob::cancel()` that sends `DELETE /jobs/<id>` - rule 7 of this package only stops *listening*, so the sidecar
keeps working on a split the user has given up on, and its stems are simply never imported.
