---
id: WP-1056
title: "Split and transcribe - a sample clip's menu action that splits the clip into stems and transcribes each checked stem into its own note track, one sidecar job at a time"
phase: B
status: ready
depends_on: [WP-1055, WP-1012, WP-1033, WP-1034]
estimate_agent_hours: 2
human_review: none
touches: [include/SplitAndTranscribeWindow.h, src/gui/SplitAndTranscribeWindow.cpp, include/StemSplitJob.h, src/core/StemSplitJob.cpp, src/gui/clips/SampleClipView.cpp, src/gui/CMakeLists.txt, tests/src/core/SplitAndTranscribeWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

PLAN section 3 lists the T1 combination "split, then transcribe": the user right-clicks a sample clip,
picks which stems they want as notes, and gets the stem tracks of "Split stems" plus one note track per
picked stem, as if they had run "Audio to MIDI" on each stem file by hand. Both halves are on `main`
already and are reused here, never rewritten:

* `ai::StemSplitJob` (`include/StemSplitJob.h`) - submits `demucs`/`separate`, polls, loads the
  `stems.json` the sidecar wrote and adds one sample track per stem (`addStemTracks()`), then emits
  `finished(int tracks)`; or `failed(const QString&)`.
* `ai::TranscribeJob` (`include/TranscribeJob.h`) - submits `basicpitch`/`transcribe` for one audio file,
  polls, reads the MIDI file and adds one instrument track (`addNoteTrack()`), then `finished(1)`, or
  `finished(0)` for a MIDI file without notes; or `failed(...)`.
* `StemSplitProgressWindow` (WP-1012, WP-1034): "Split stems" - how a split is started from a clip
  (`PathUtil::toAbsolute( clip->sampleFile() )`, `setJobTimeout( 3600000 )`, the clip muted once tracks
  arrived) and the gate `StemSplitProgressWindow::canSplitStems( clip )`.
* `AudioToMidiProgressWindow` (WP-1033): "Audio to MIDI" - a `TranscribeJob` with its own defaults.
* `SidecarProgressWindow` (WP-1055, `include/SidecarProgressWindow.h`): the shared window - step,
  percent and error lines, the Start/Cancel row, `adoptJob()`, the four-step `letGoOfJob()`, the virtual
  `jobFinished()`, `cancel()`, the hide-on-close `closeEvent()`, and the free function
  `lmms::aiSidecarPort( int* )` (the `LMMS_AI_SIDECAR_PORT` rule). Read its header completely first: this
  package is the first window built on it.

Also read `tests/src/core/AudioToMidiProgressWindowTest.cpp` and `tests/src/core/StemSplitJobTest.cpp`:
their fake sidecar, WAV / MIDI / `stems.json` writers and `pumpUntil()` are what your test needs.

One thing is missing on `main` and is added here: the split job does not tell anyone **which stem files**
it loaded. The window needs them (each transcription reads the file the split wrote), so `StemSplitJob`
gets one read-only accessor, `stems()`.

## Spec - normative

Namespace `lmms::gui` for the window, `lmms::ai` for the job; LMMS style (tabs, braces as the surrounding
files). No new dependency, no thread, no network of your own (the jobs talk to the sidecar).

### 1. Files

New: `include/SplitAndTranscribeWindow.h`, `src/gui/SplitAndTranscribeWindow.cpp`,
`tests/src/core/SplitAndTranscribeWindowTest.cpp`. Modified: `include/StemSplitJob.h`,
`src/core/StemSplitJob.cpp`, `src/gui/clips/SampleClipView.cpp`, `src/gui/CMakeLists.txt` (one line
`gui/SplitAndTranscribeWindow.cpp`), `tests/CMakeLists.txt` (one line
`src/core/SplitAndTranscribeWindowTest.cpp`) - each new list line exactly once, at its sorted position.
`include/StemSplitJob.h`, `src/gui/clips/SampleClipView.cpp` and the two CMake files only get lines
**added** (nothing in them deleted or changed). **Nothing else** - in particular these stay byte-for-byte as
on `main`: `include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`,
`include/AudioToMidiProgressWindow.h`, `src/gui/AudioToMidiProgressWindow.cpp`,
`include/SidecarProgressWindow.h`, `src/gui/SidecarProgressWindow.cpp`, `include/TranscribeJob.h`,
`src/core/TranscribeJob.cpp`, `include/StemBundle.h`, `include/StemImport.h`, and the tests
`StemSplitJobTest.cpp`, `StemSplitProgressWindowTest.cpp`, `AudioToMidiProgressWindowTest.cpp`,
`SidecarProgressWindowTest.cpp`.

Size for planning: the reference is about 370 changed source lines (header ~110, window ~240, job ~18,
wiring 4), test not counted.

### 2. `ai::StemSplitJob::stems()` - the stems the split produced

In `include/StemSplitJob.h` add `#include "StemBundle.h"` and, public:

```cpp
const std::vector<StemBundleEntry>& stems() const;
```

It returns the `stems` of the bundle the "done" snapshot named - each entry's `name` and its absolute
`filePath`, exactly as `loadStemBundle()` returned them (sorted by name) - and it is set **after**
`addStemTracks()` and **before** `finished()` is emitted, so that a slot connected to `finished` sees
them. It is empty before the job is done and stays empty after a failure. Nothing else of the job
changes: same requests, same messages, same signals (`StemSplitJobTest` keeps passing unchanged).

### 3. The window - interface, exact

```cpp
class QCheckBox; // forward-declared OUTSIDE namespace lmms, like the base's Qt classes

namespace lmms::gui
{
class LMMS_EXPORT SplitAndTranscribeWindow : public SidecarProgressWindow
{
	Q_OBJECT
public:
	explicit SplitAndTranscribeWindow( SampleClip* clip, QWidget* parent = nullptr );
	static QStringList stemNames();
	QCheckBox* stemBox( const QString& stem ) const;
	SampleClip* clip() const;
	static void addSplitAndTranscribeAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static SplitAndTranscribeWindow* openSplitAndTranscribe( SampleClip* clip, QWidget* parent );
public slots:
	void start();
	void jobFinished( int result ) override;
};
}
```

Private members are yours (the reference keeps the clip as a `QPointer<SampleClip>`, the boxes, a
`QPointer<ai::StemSplitJob>`, the stems, the list of stems still to do, n, and the port).

* `stemNames()` returns exactly `bass`, `drums`, `other`, `vocals`, in this order (the four stems Demucs
  writes, sorted the way `stems.json` is). `stemBox( stem )` returns that stem's check box, `nullptr` for
  any other string (also `keys` and `Bass`). `clip()` is the clip the window was built for, or `nullptr`
  once that clip is gone.
* The constructor calls the base with the title `tr( "Split and transcribe" )`, does **not** show the
  window, connects the base's `startRequested()` to `start()`, and connects the clip's
  `QObject::destroyed` to the base's `cancel()` (§7).

### 4. What the window looks like

The base's `QVBoxLayout` (`layout()`) gets the four check boxes **inserted at its top**, so that the
layout holds exactly 8 items, top to bottom: the `QCheckBox`es `bass`, `drums`, `other`, `vocals` (texts
exactly the stem names, not translated: they are the sidecar's names), then the base's step line, percent
line (`0%`), error line, then the base's `Start`/`Cancel` row. Add no other widget: no caption label, no
group box, no extra button (the window has exactly 4 `QCheckBox`es, 2 `QPushButton`s, and its only
`QLabel`s are the base's three).

Strings that must not appear in the code of the two new window files (the check reads them with comments
blanked; nothing else is rejected for how it is written): never modal - `setWindowModality`, `->exec(`,
`.exec(`, `QMessageBox`, `QDialog`; no thread, process or network of its own - `QThread`, `QtConcurrent`,
`std::thread`, `QProcess`, `QTcpSocket`; the environment is never written - `putenv`, `setenv`; and a job is
never deleted by hand - no `delete job`, `delete m_...` or `delete this` in `src/gui/SplitAndTranscribeWindow.cpp`
(jobs go only through the base's `adoptJob()` / `letGoOfJob()`).

**Default: only `bass` is checked.** Why: the bass stem is a single line, the one part Basic Pitch
transcribes well on its own; drums are unpitched (a note track of them is noise), and `other` and
`vocals` are often polyphonic or sung with slides. The user ticks more when they want them.

### 5. The menu item

`addSplitAndTranscribeAction( menu, clip, parent )`: a null `menu` is left alone. Otherwise it adds
exactly **one** item `tr( "Split and transcribe" )`, enabled exactly when
`StemSplitProgressWindow::canSplitStems( clip )` (so disabled for a null clip, a clip without a file, and
a clip whose file has a handful of frames, `sampleLength() == 0`) - the item is there even when disabled.
Adding it starts nothing. Triggering it calls `openSplitAndTranscribe( clip, parent )` and nothing else
(it **starts no job**: the user chooses the stems first).

`openSplitAndTranscribe( clip, parent )`: `nullptr` (and no window) when `canSplitStems( clip )` is
false. Otherwise the one window of that clip: if `parent` has a **direct child**
`SplitAndTranscribeWindow` whose `clip()` is `clip`, that one is `openOrRaise()`d and returned; else a new
`SplitAndTranscribeWindow( clip, parent )` is built, `openOrRaise()`d and returned. A different clip with
the same parent gets its own window; with a null `parent` every call builds a new one.

In `src/gui/clips/SampleClipView.cpp` (`#include "SplitAndTranscribeWindow.h"`, sorted), the new item
comes **directly after** the "Audio to MIDI" item - these two lines, adjacent, in this order:

```cpp
	AudioToMidiProgressWindow::addAudioToMidiAction(cm, m_clip, this);
	SplitAndTranscribeWindow::addSplitAndTranscribeAction(cm, m_clip, this);
```

### 6. Start and the chain

`start()` - `Start` and a programmatic call are the same - checks in this order, and the first that
applies ends it:

1. A chain is running (`hasJob()`): nothing at all happens - no request, no line changes.
2. `!StemSplitProgressWindow::canSplitStems( clip() )` (the clip is gone, or has no audio any more):
   nothing at all happens - no request, no message.
3. `aiSidecarPort( &port )` is false: the error line shows exactly
   `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` (the sibling windows' message), step and percent lines
   unchanged, no job, nothing added; the window stays open, and a later Start with a port works. Use the
   base's free function `aiSidecarPort(` - do not read the environment yourself (no
   `qEnvironmentVariable`, `qgetenv` or `getenv` in the window), and never write it.

Otherwise the chain starts:

* **The port is read once, here, and used for every job of this chain**; changing
  `LMMS_AI_SIDECAR_PORT` while it runs changes nothing.
* **The boxes are read once, here**: the checked stems, in check-box order (`bass`, `drums`, `other`,
  `vocals`), are the chain's list; n is its length. Ticking boxes while it runs changes nothing.
* The error line is cleared (`showFailure( QString() )`), the step line becomes `Splitting stems...`, the
  percent line `0%` - all before the first request goes out.
* The split job is exactly the one "Split stems" runs: `new ai::StemSplitJob( port,
  PathUtil::toAbsolute( clip->sampleFile() ) )`, `setJobTimeout( 3600000 )`, the poll interval left at
  the job's default (500 ms). It is adopted with the base's `adoptJob()` (which makes it the window's
  child and wires progress / failed / finished), then `start()`ed.

`jobFinished( int result )` (the override; the base's version is not called):

* After the **split**: take the job's `stems()` (§2); if `result >= 1` and the clip is still there,
  `setMuted( true )` on it - exactly the "Split stems" rule. Then let go of the job (`letGoOfJob()`).
* After a **transcription**: let go of the job. `result` 0 (a MIDI file without notes, no track added)
  is not a failure: the chain goes on.
* Then the next stem of the list, if any - its step k counts from 1 among the checked stems:
  * if the split's `stems()` has no entry of that name, the chain ends with the failure
    `transcribe <stem>: the split produced no stem named <stem>`;
  * else the step line becomes `Transcribing <stem> (<k> of <n>)...`, the percent line `0%` (reset for
    every step), and `new ai::TranscribeJob( port, <that entry's filePath> )` - the stem **file** the
    split wrote, absolute - is adopted and started, keeping the job's own defaults (poll 500 ms, timeout
    300000 ms) and no pitch range: exactly what "Audio to MIDI" runs on that file.
* No stem left: the **clean end** - the window hides (`hide()`), holds no job, and the error line is
  empty. With nothing checked the chain is the split alone and ends here right after it.

One job at a time: the next job is created only inside `jobFinished()` of the previous one, so the sidecar
never has two requests of this window out at once.

**The tracks** (count deltas, never song totals, in tests): the split adds one sample track per bundle
stem, named after the stem, sorted (WP-1004 / WP-1012, unchanged). Each transcription then appends one
instrument track holding one MIDI clip **at position 0** (the start of the song, where the stem tracks'
clips start too - the stems cover the whole file, so the notes line up with them), plus its mixer channel,
named by `TranscribeJob`'s own rule: **the stem file's base name**. The real sidecar writes the stems as
`<stem>.wav`, so the note track of `bass` is named `bass` - the name "Audio to MIDI" gives when run on that
file. This package adds no naming of its own (the sample track and the note track of one stem then share
the stem's name; their kinds - sample vs instrument track - tell them apart).

### 7. Failures, Cancel, close, the clip going away

A **failure** ends the chain: the message is on the error line, the window **stays open**, the job is let
go of (`hasJob()` false), no further job starts, and every track already added stays. The messages,
exactly:

* split job `failed( m )`: `split stems: <m>` (e.g. `split stems: job s1 failed: demucs ran out of memory`);
* transcription of `<stem>` `failed( m )`: `transcribe <stem>: <m>` (e.g.
  `transcribe other: job t2 failed: no pitch found`); the step line keeps that step's text;
* a checked stem the split did not produce: `transcribe <stem>: the split produced no stem named <stem>`
  (stems before it in the list were transcribed and stay).

The base already connects `failed` to `showFailure()` with the job's own message; connect your own
handler **after** `adoptJob()` so the composed message is the one left on the line.

A later Start after a failure runs a whole new chain (error line cleared first).

**Cancel** (the base's `cancel()`) and **closing** the window (the base's `closeEvent()`) are the same: the
running job is let go of, the window hides, no further job starts, tracks already added stay, the clip's
mute is whatever it already was (Cancel during the split: no stems, no mute; Cancel during transcription
k: the stem tracks and the note tracks of steps before k stay, nothing after). That includes a Cancel
while a request of the running job is out: nothing is added after it.

**The clip goes away** - the user deletes it, deletes its track, or the song is cleared
(`Song::clearProject()`): its `destroyed` signal runs `cancel()`, so it is exactly Cancel - no crash, no
further job, nothing added afterwards, no message. `clip()` is `nullptr` from then on, and a Start does
nothing (§6 step 2).

**Lifetime** (the base's rules, unchanged): the window never deletes itself; it is a child of `parent`,
hidden after Cancel, close, a clean end, and stays reusable - a later Start runs a new chain (a second
chain on the same clip adds a second set of tracks). A second Start while a chain runs does nothing (§6).

### 8. Test - `tests/src/core/SplitAndTranscribeWindowTest.cpp`

QtTest (`QTEST_MAIN(SplitAndTranscribeWindowTest)`, `#include "SplitAndTranscribeWindowTest.moc"`), one
sorted line in `LMMS_TESTS`. `Engine::init(true)` in `initTestCase` with
`qputenv("LMMS_PLUGIN_DIR", <applicationDirPath>/../plugins)` first (the note track wants the
tripleoscillator), `Engine::destroy()` in `cleanupTestCase`. A fake sidecar (`QTcpServer` on 127.0.0.1,
canned responses, request log - copy it from `AudioToMidiProgressWindowTest.cpp`), real `stems.json` +
WAV fixtures and standard MIDI files in a `QTemporaryDir`, and the real snapshot shapes: split done carries
`result.stems_file` (absolute), transcribe done carries `result.artifacts.midi` (absolute), a failed
snapshot carries `error.message`. JSON fixtures as escaped C++ strings (raw string literals break moc 5.15).

Traps measured while drafting:
* Count track **deltas** from a count taken at the start of each slot: every fixture clip adds a sample
  track of its own and every finished split adds its stems, so song totals drift from slot to slot.
* A Cancel, close or clip deletion issued **from the test function** lets go of the job with
  `deleteLater()`, but outside a running event loop the deletion does not happen by itself, and a poll
  timer the job armed before still fires once (one more status request). The application's event loop
  deletes the job right away; emulate it with
  `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` right after the Cancel. To cancel
  while a request is out, answer it late (`delayMs`) and fire the Cancel from a `QTimer::singleShot` that
  runs inside the client's wait.
* An unanswered request costs exactly 10000 ms (`sidecar request timed out after 10000 ms`) - use a
  delayed answer well under that, never no answer.
* `menu->addAction()` needs `<QAction>`/`<QMenu>`; the jobs run at a 500 ms poll, so one chain of a
  split and two transcriptions takes ~3 s.

These six slots, by these names (more are welcome):
`the_boxes_are_the_four_stems_with_only_bass_checked`,
`no_port_at_start_says_so_and_starts_nothing`,
`the_checked_stems_are_transcribed_one_after_another`,
`a_failed_transcription_keeps_what_arrived`,
`cancel_during_a_transcription_keeps_the_tracks_it_brought`,
`a_deleted_clip_ends_the_chain`.

### 9. What must stay green

The build is warning-free, `SplitAndTranscribeWindowTest` passes, and no test program that passed on
`main` stops passing (other packages add test programs: never count them).

## Acceptance criteria

* [ ] Only the files of §1 changed; the two list lines once each and sorted; `StemSplitJob.h`,
      `SampleClipView.cpp` and the CMake files only gained lines; the files listed as unchanged are
      byte-for-byte as on `main`.
* [ ] `StemSplitJob::stems()` exists as stated, is filled before `finished()` (sorted by name, absolute
      files) and is empty before and after a failure.
* [ ] The interface of §3 is exactly there; the window derives from `SidecarProgressWindow`.
* [ ] Layout: the four boxes `bass`, `drums`, `other`, `vocals` on top (only `bass` checked), then the
      three lines and the `Start`/`Cancel` row - 8 items, 4 check boxes, 2 buttons, non-modal.
* [ ] The item "Split and transcribe" sits right after "Audio to MIDI", is gated by `canSplitStems()`,
      and a trigger opens (or raises) the clip's one window and starts nothing.
* [ ] Start: running -> nothing; no splittable clip -> nothing; no port -> the exact message, nothing
      started, a later Start works; the port and the boxes are read once per Start.
* [ ] The chain: the split exactly as "Split stems" (absolute file, 3600000 ms, 500 ms, the clip muted),
      then per checked stem in check-box order one `TranscribeJob` on that stem's file (500 ms / 300000
      ms), one request out at a time; step lines `Splitting stems...` and
      `Transcribing <stem> (<k> of <n>)...`, percent `0%` at every step's start; tracks: the stems, then
      one note track per stem with notes, at position 0, named after the stem file.
* [ ] Nothing checked = split only; a transcription with no notes continues the chain; a clean end hides.
* [ ] Each failure message exactly as in §7, with what was added kept and nothing started after.
* [ ] Cancel during the split and during transcription k, closing, deleting the clip and clearing the
      song all stop the chain at once: nothing further requested or added.
* [ ] A second Start while running does nothing; a Start after the end runs a new chain.
* [ ] The six named test slots exist and pass; warning-free; no test that passed on `main` regresses.

## Real-run bar

Gate needs-run: the planner runs the built commit with the REAL sidecar (Demucs + Basic Pitch) through the
menu action on 3 LMMS demo songs rendered whole by `lmms render`, chosen by the planner and frozen in
agent-build-kit/loop-lmms/e2e/bars/WP-1056.sh before any scoring (never seen by the drafter or implementer),
each with a project track that plays a single-line bass. These 3 songs are the hold-out set; each render
is used at its own sample rate, not converted. Boxes bass and other checked. PASS when:
(1) on 3 of 3 the chain ends cleanly - the split's stem tracks are added and the clip muted exactly as
"Split stems" does, then exactly one note track per checked stem, named as the task states, with notes, in
check-box order; nothing else added;
(2) on 2 of 3 the bass note track matches the project's own bass track: at least 50% of its truth notes
found within one key (or exactly one octave off) and 80 ms at one global time shift;
(3) one run cancelled during the second transcription keeps the split tracks and the first note track and
adds nothing after;
(4) with LMMS_AI_SIDECAR_PORT unset, Start shows the task's exact error and adds nothing.
PLUS one click-through in the real LMMS GUI on a virtual display (agent-build-kit/loop-lmms/e2e/gui.sh)
with the sidecar: right-click -> "Split and transcribe" -> Start, screenshots of the steps and of the
resulting tracks. The planner runs all of this; it is not the agent's job.

## Out of scope

* Changing `StemSplitProgressWindow`, `AudioToMidiProgressWindow`, `SidecarProgressWindow` or
  `TranscribeJob`; rewiring the two old windows onto the base.
* Renaming the note tracks, moving their clips to the clip's position, pitch ranges per stem, velocities.
* Skipping a missing stem and going on, retrying a failed step, running steps in parallel.
* Disabling the boxes or the Start button while running, a progress bar, translations.

## Git

* Branch `wp-1056-split-and-transcribe` from `main`.
* One commit; message: `WP-1056: "Split and transcribe" on a sample clip - the stem split, then each checked stem transcribed into its own note track`.
* Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1056-split-transcribe-mega.md` with the
  handoff filled.
* Do not push or merge. Do not commit anything under a submodule path.

---
## Handoff report - completed by the agent

### What I did
* `ai::StemSplitJob::stems()` added (header include + accessor + member; `m_stems` is set from the loaded bundle after `addStemTracks()` and before `finished()`).
* New `SplitAndTranscribeWindow` (derives `SidecarProgressWindow`): 4 check boxes inserted at the top of the base layout (only `bass` checked), `start()` chain (split job as "Split stems", then one `TranscribeJob` per checked stem on the stem file, created only inside `jobFinished()`), failure handlers connected after `adoptJob()`, clip `destroyed` -> `cancel()`, menu item and `openSplitAndTranscribe()`.
* Wired in `SampleClipView.cpp` right after the "Audio to MIDI" item; one line each in the two CMake lists.
* New test with the six named slots plus the window-layout/menu checks.

### Decisions
* The menu item uses its own `QAction` (not `addMenuAction`): the one-window-per-clip rule is "direct child of parent whose `clip()` is the clip", which `openSplitAndTranscribe()` implements.
* A phase is told apart by `m_splitJob` (a QPointer set at Start, cleared when the split ends or the chain fails).

### Acceptance (commands and output)
* Build: `bash agent-build-kit/loop/tools/lz_build.sh <worktree> --test --out lmms-spike/wpimpl/b1056` -> rc 0, 0 `warning:` lines in the log.
* `cd b1056/tests && QT_QPA_PLATFORM=offscreen ctest` -> `100% tests passed, 0 tests failed out of 52`.
* `./SplitAndTranscribeWindowTest` -> `Totals: 8 passed, 0 failed` (initTestCase, cleanupTestCase and the six named slots plus nothing skipped; the boxes slot also covers layout of 8 items, 4 check boxes, 2 buttons, 3 labels, non-modal, menu item and one window per clip).
* Forbidden-string grep over the two new window files (QMessageBox, QDialog, exec(, QThread, setenv, putenv, delete, getenv, qgetenv): no hits.
* `git diff --numstat`: StemSplitJob.h +8, StemSplitJob.cpp +8/-1, gui/CMakeLists +1, SampleClipView +2, tests/CMakeLists +1; new header 117 lines, new cpp 242 lines.
* Not covered by me: the real-sidecar bar (planner's job).
