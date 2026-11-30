---
id: WP-1034
title: after a finished split the clip that was split is muted, so it is not heard under its own stems
phase: B
status: ready
depends_on: [WP-1011, WP-1012, WP-1025, WP-1026]
estimate_agent_hours: 1
human_review: none
touches: [include/StemSplitProgressWindow.h, src/gui/StemSplitProgressWindow.cpp, tests/src/core/StemSplitProgressWindowTest.cpp, TASKS/WP-1034-split-stems-mute-split.md]
---

## Context - why this exists
This is step 3 of the milestone "Split stems in the GUI" (`dz/docs/PLAN.md`, phase B: "right-click audio clip ->
'Split stems' -> background job -> tracks appear"). Everything needed is on `main`: `ai::StemSplitJob` (WP-1011) does
the split and puts the stems into the song itself, and `StemSplitProgressWindow` (WP-1012) is the visible half - the
`Split stems` menu item, the non-modal window, `startStemSplit()`, and the `jobFinished` slot that lets go of the job
and hides the window.

Owner request 2026-11-30: **after a successful split the original clip is muted**, so that the user does not hear the
original loop on top of the stems that were just added. Today the clip is left exactly as it was (WP-1012 rule 6, and
its acceptance criterion 6, say so out loud) - which is right for a package that did not want to touch the user's
audio, and wrong for the feature the owner now wants: with a stem set imported, the original clip is double audio.

This package is deliberately small: it is the one line that mutes the clip, in the one place that already knows when
the stems have arrived, plus the pointer that makes it safe. **It changes nothing about how the split is started, run,
reported or imported.**

Existing code this package reuses (read it first, do not reimplement it):
`include/StemSplitProgressWindow.h` / `src/gui/StemSplitProgressWindow.cpp` (WP-1012 - the whole file, in particular
`startStemSplit()`, `jobFinished()`, `cancel()`, `closeEvent()` and `letGoOfJob()`);
`include/Clip.h` and `src/core/Clip.cpp` (`mapPropertyFromModel(bool,isMuted,setMuted,m_mutedModel)`, `toggleMute()`,
and the `setJournalling(false)` / `setJournalling(true)` pair around the constructor);
`src/gui/clips/ClipView.cpp` (`ClipView::toggleMute()` - how the GUI mutes a clip, and why that is already undoable);
`src/core/AutomatableModel.cpp` (`setValue()` - the checkpoint of the old value) and `src/core/ProjectJournal.cpp`
(`undo()`); `tests/src/core/StemSplitProgressWindowTest.cpp` (the four existing slots, `newClip()`, `writeWav()`).

## Spec - normative
Everything is in namespace `lmms::gui`, LMMS style (tabs, braces of the surrounding file). No new dependency, no
network except the sidecar on 127.0.0.1, no threading.

### 1. Files
Modified, and only these: `include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`,
`tests/src/core/StemSplitProgressWindowTest.cpp`. **No** new file, **no** CMake line (no new source file, no new test
file), nothing in `src/core/`, nothing in `src/gui/clips/`.
`StemSplitJob` and the importing (`loadStemBundle()`/`addStemTracks()`) are not touched at all: the tracks keep being
added by the job exactly as they are today.

### 2. The header: what changes and what does not
Add `#include <QPointer>` next to the other Qt includes. `class LMMS_EXPORT StemSplitProgressWindow : public QWidget`
and its `Q_OBJECT` stay as they are. The class keeps its constructor exactly as it is -
`StemSplitProgressWindow( ai::StemSplitJob* job, QWidget* parent = nullptr )` - and so do `canSplitStems()`,
`addSplitStemsAction()`, `startStemSplit()`, `percentText() const`, `errorText() const`, `hasJob() const`,
`updatePercent( int percent )`, `showFailure( const QString& error )`, `cancel()` and `closeEvent()`.

The finished slot learns how many tracks arrived. In the `public slots:` section, exactly this declaration:

    void jobFinished( int tracks );

(The old no-parameter `jobFinished()` is gone; the constructor's `connect(m_job, &ai::StemSplitJob::finished, ...)`
still connects to it unchanged, since `StemSplitJob::finished` already carries the track count.)

One new private data member, exactly this one:

    QPointer<SampleClip> m_splitClip;

It is the clip this window was started for. `QPointer` and nothing else - the user can delete the clip, or its whole
track, while the job is still running, and the window must then simply have nothing to mute. No raw
`SampleClip*`, no clip id, no lookup by sample file.

Update the class doc so that it says what the window does now: it mutes the clip the split was started for once the
job has added its stem tracks.

### 3. Where the clip is remembered: `startStemSplit()` only
`startStemSplit()` is the only code that ever writes `m_splitClip`, and it writes it exactly once, on the window it
just constructed, after the constructor and before the window is shown:

        auto window = new StemSplitProgressWindow(job, parent);
        window->m_splitClip = clip;

The constructor never sets it, nothing re-points it, nothing clears it (not in `jobFinished()`, not in `cancel()`, not
in `closeEvent()`). A window built by hand - as the existing WP-1012 slots do, and as a test may - therefore knows no
clip and mutes nothing, even when it is handed a job whose audio file is exactly that clip's sample file. That is on
purpose: the mute belongs to "the user started this split for this clip", not to "some job happened to finish".

### 4. The mute: this order, and these conditions only
`jobFinished( int tracks )` does, in this order:

1. `letGoOfJob();` - unchanged from WP-1012 (disconnect, stop polling, `deleteLater()`).
2. `hide();` - unchanged.
3. the mute, and only then.

The clip is muted **only when both** hold: the job reported **at least one** track added (`tracks >= 1`; `0` and any
negative count mean nothing arrived), **and** the remembered clip pointer is not null. How you spell that test is
yours; the behaviour is not. It stays a two-way test around one call whose argument is the constant `true` - the track
count is tested in the condition, not passed into `setMuted()`. The only thing done to the clip is its own muted model:

        if (tracks >= 1 && m_splitClip != nullptr)
        {
            m_splitClip->setMuted(true);
        }

The clip is never muted anywhere else in this class, and never for anything else:

- a job that `failed()`: the window keeps its error line (WP-1012 rule 7), the clip is untouched;
- `Cancel`, and closing the window: after that the window is disconnected from its job, so a `finished` that still
  arrives from a job that was out changes nothing - the clip is not muted later either;
- no usable `LMMS_AI_SIDECAR_PORT`: no job, no mute, however long such a window sits there;
- `startStemSplit()` returning `nullptr` for a clip that cannot be split: untouched.

**Tracks first, then the mute.** The job has already added its stem tracks before it emits `finished`, so the order
falls out of the sequence above - but it matters and is checked: while the job is running, and at the moment each
stem track appears in the song, the split clip must still be unmuted. The window adds no track itself; the names
`addStemTracks`, `loadStemBundle`, `SampleTrack`, `submitJob` and `jobStatus` must not appear in
`src/gui/StemSplitProgressWindow.cpp`.

### 5. Exactly what "mute the clip" means, and what it must not reach
- It is the **clip's own** muted model. Never the track's (`Track::setMuted`), never the mixer, never
  `Track::setMutedBeforeSolo`.
- **Only that clip.** Other clips of the same track stay as they are, and other clips that use the same sample file -
  on that track or on another - stay as they are.
- Nothing else about the clip changes: same file, same length, same position, same name, same solo and auto-resize
  flag, same track, and the sample file on disk is byte for byte unchanged. Do not rename it, do not move it, do not
  resize it, do not delete or replace it, do not record that it was split.
- `toggleMute()` is never used here: it flips, and a clip the user had muted already must **stay** muted - and must
  not become unmuted or become a second undo step. Only the "set to muted" call.
- A clip that is already muted stays muted: `setMuted(true)` on it changes nothing (its model reports the value as
  unchanged and journals nothing).

### 6. Undo: one step, taken by the model itself
`Clip::setMuted()` goes through `m_mutedModel`, and `AutomatableModel::setValue()` pushes the checkpoint of the old
value itself - that is the whole mechanism `ClipView::toggleMute()` relies on, and it is what makes **one undo** in
LMMS unmute the clip again. So this package does nothing for undo beyond calling `setMuted()`:

- **no** `addJournalCheckPoint()` anywhere in `src/gui/StemSplitProgressWindow.cpp`, no `saveJournallingState()`, no
  `journallingObject()` element; the file does not name `ProjectJournal` at all. An extra checkpoint would make the
  first undo a no-op instead of an unmute, which is exactly what must not happen.
- Verified in this tree, and something you should confirm rather than assume: journalling is switched on globally by
  `Engine::init(true)` (`src/core/Engine.cpp`) and stays on when a project is loaded; `Clip` disables journalling only
  around its own constructor and switches it back on (`src/core/Clip.cpp`), so the clip's mute model does journal.
  The stem tracks the job added are **not** undone - track creation is not journalled in LMMS today and this package
  does not change that. One undo brings the clip back, and the stem tracks stay.
- A second (or third) `finished` for the same window changes nothing more and journals no second step: after
  `jobFinished(1)` twice, one undo still unmutes.

### 7. The clip may be gone
`m_splitClip` is a `QPointer`, so a clip deleted while the split runs (or a whole track deleted) leaves a null pointer
and `jobFinished()` simply mutes nothing: **no crash**, and the stem tracks are added anyway. Deleting the track the
clip was on is the same case.

### 8. Sentences to update
WP-1012 said the split leaves the clip alone; that is no longer true, so update the sentences that say so in the two
files you are allowed to change: the class doc of `include/StemSplitProgressWindow.h`, and the comment above the slot
of `tests/src/core/StemSplitProgressWindowTest.cpp` that reports what a finished job does to the clip - it now mutes
that clip. Do not edit `TASKS/WP-1012-*.md` or any other task file: your own task file (`TASKS/WP-1034-*.md`) is the
record of the change.

### 9. The test
Extend `tests/src/core/StemSplitProgressWindowTest.cpp`. Keep the four existing slots with their current names and
what they check - `can_split_stems_only_for_clips_with_a_file_sample`,
`window_shows_percent_and_error_from_the_job`, `cancel_closes_the_window_and_gives_up_the_job`,
`no_sidecar_port_shows_the_error_only` - and add exactly one new slot, spelled like this:

- `the_finished_job_mutes_only_the_clip_that_was_split` - one sample track with two clips of the same sample file and
  a third clip of that file on a second track; through `startStemSplit()` (with `LMMS_AI_SIDECAR_PORT` empty, so the
  window has no job and you reach its `jobFinished( ... )` directly): `jobFinished(0)` leaves every clip unmuted,
  `jobFinished(1)` mutes the split clip only - not its track, not the other clip of the track, not the clip of the
  same file elsewhere - leaves name, position, length, sample file and track of the split clip as they were, and one
  `Engine::projectJournal()->undo()` after it leaves the clip unmuted again.

Driving a real job end to end needs the fake sidecar of `tests/src/core/StemSplitJobTest.cpp`; you do not have to
duplicate it here (the acceptance check does that path against a real sidecar). `setSampleFile()` throws for a path
that does not exist, so keep using `writeWav()` fixtures.

## Acceptance criteria
Every one checked, with the commands and their output in the handoff report.
1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"` succeeds, its log has **0
   `warning:` lines**, and `cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8`
   reports 100% passed - including `StemSplitProgressWindowTest`.
2. Only the three files of rule 1 changed; no CMake list changed; `StemSplitJob`, `StemImport` and `StemBundle` are
   untouched.
3. A split driven end to end (real sidecar answers, real stems imported) ends with: the stem tracks added, the window
   hidden, and the clip that was split **muted** - while its **track** is unmuted and every clip of every new stem
   track is unmuted. One track added is enough; two work the same way.
4. `jobFinished` with `0` tracks leaves the clip unmuted - the same window with the same clip does mute it when the
   count is 1. A `failed` job, `Cancel` before `finished`, closing the window before `finished`, and no sidecar port
   each leave the clip unmuted and add no track.
5. A clip the user had muted is still muted afterwards (it was never toggled), and nothing else about the split clip
   changed: name, position, length, sample file, track, solo, and the WAV's bytes.
6. Only the clip that was split is muted: a second clip of the same track and a clip of the same sample file on
   another track are unmuted.
7. The mute comes after the tracks: at 99% progress no stem track exists and the clip is unmuted; when a stem track
   appears in the song the clip is still unmuted; after the window is hidden the track is there and the clip is muted.
8. One undo after the mute leaves the clip unmuted again (`Engine::projectJournal()->canUndo()` true before it), the
   clip's other properties unchanged, and the stem tracks still in the song. A second `finished` journals no second
   step: after two of them, one undo still unmutes.
9. Deleting the clip - or its track - while the split is running does not crash, and the stem tracks are added anyway.
10. A window constructed by hand, even with a job for that very sample file, mutes nothing.
11. `jobFinished( int tracks )` and `QPointer<SampleClip> m_splitClip;` are in the header as in rule 2, the constructor
    and the rest of the interface are unchanged, `m_splitClip` is written in exactly one place
    (`window->m_splitClip = clip;` in `startStemSplit()`), and the widget's code contains no `toggleMute`, no
    `addJournalCheckPoint`, no `ProjectJournal` and no track-adding call.

## Out of scope
- Any change to `ai::StemSplitJob`, `loadStemBundle()`, `addStemTracks()` or the stems format: not one line.
- Making the stem tracks undoable, or journalling track creation: LMMS does not journal it today and this package does
  not start. `PROPOSE:` note in the handoff if you think it should.
- Deleting, removing, replacing, renaming, moving or shortening the original clip; a "replace with stems" option; an
  "undo the split" action; a way to un-mute in one click beyond the ordinary undo.
- Muting the clip's **track**, or un-muting any clip: nothing ever un-mutes anything.
- Muting on `failed`, on `Cancel`, on closing, or without a port; a confirmation dialog; remembering the mute in the
  project or in `.ai/`; provenance.
- Anything for clips that are not sample clips, for several splits at once, or for jobs the user did not start from a
  clip.
- Keyboard shortcuts, icons, translations.

## Git
- Branch `wp-1034-split-stems-mute-split` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1034: mute the clip that was split once its stem tracks are in the song`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1034-split-stems-mute-split.md` with the handoff
  filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What changed
Exactly the three files of rule 1.

* `include/StemSplitProgressWindow.h` - `#include <QPointer>` next to the other Qt includes; the finished slot is now
  `void jobFinished( int tracks );` (the no-parameter one is gone); one new private member
  `QPointer<SampleClip> m_splitClip;`; the class doc says what the window does now. Constructor, `canSplitStems()`,
  `addSplitStemsAction()`, `startStemSplit()`, `percentText()`, `errorText()`, `hasJob()`, `updatePercent()`,
  `showFailure()`, `cancel()`, `closeEvent()` and `letGoOfJob()` are untouched (`git diff` shows no line of theirs
  changed).
* `src/gui/StemSplitProgressWindow.cpp` - two edits. `startStemSplit()`: `window->m_splitClip = clip;` right after the
  constructor and before `window->show()`. `jobFinished(int tracks)`: `letGoOfJob(); hide();` unchanged and first, then
  `if (tracks >= 1 && m_splitClip != nullptr) { m_splitClip->setMuted(true); }`. Nothing else.
* `tests/src/core/StemSplitProgressWindowTest.cpp` - the four existing slots kept with their names and checks (one
  comment above `window_shows_percent_and_error_from_the_job` updated per rule 8), plus exactly one new slot
  `the_finished_job_mutes_only_the_clip_that_was_split`, and one new `#include "ProjectJournal.h"` for the undo check.

Confirmed rather than assumed, as rule 6 asks: `Engine::init(true)` sets `ProjectJournal::setJournalling(true)`
(`src/core/Engine.cpp:81`), `Clip`'s constructor wraps its own initialisation in `setJournalling(false)`/`true`
(`src/core/Clip.cpp:53-56`), `AutomatableModel::setValue()` calls `addJournalCheckPoint()` itself
(`src/core/AutomatableModel.cpp:303`) and returns before that when the value is unchanged (`:296-301`), and
`SampleClip::saveState()/restoreState()` carry the mute as the `"muted"` attribute (`src/core/SampleClip.cpp:332,386`).
So the clip's mute model journals, and the single `setMuted(true)` is one undo step on its own - which is what the undo
checks below measure.

### 1. Warning-free build, every unit test green
```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/wp1034"
...
/home/shubhankar_dgx/qwen-scratch/par/WP-1034-split-stems-mute-split/build/wp1034
$ echo "warnings: $(grep -c 'warning:' "$B/lz_build.log")"
warnings: 0
$ cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8
...
31/32 Test #29: StemSplitJobTest .................   Passed   15.33 sec
32/32 Test  #3: AiSidecarClientTest ..............   Passed   15.91 sec

100% tests passed, 0 tests failed out of 32

Total Test time (real) =  15.91 sec
```
`StemSplitProgressWindowTest` is ctest #30 in that list; the whole binary on its own:
```
$ QT_QPA_PLATFORM=offscreen "$B/tests/StemSplitProgressWindowTest"
PASS   : StemSplitProgressWindowTest::initTestCase()
PASS   : StemSplitProgressWindowTest::can_split_stems_only_for_clips_with_a_file_sample()
QDEBUG : ...::window_shows_percent_and_error_from_the_job() the window shows "100%" and "demucs is not running"
PASS   : StemSplitProgressWindowTest::window_shows_percent_and_error_from_the_job()
PASS   : StemSplitProgressWindowTest::cancel_closes_the_window_and_gives_up_the_job()
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...::no_sidecar_port_shows_the_error_only() no port "   ": ... "abc": ... "0": ... "-1": ... "65536": ... "47111x": ... "1.5": ...
QDEBUG : ...::no_sidecar_port_shows_the_error_only() port "1" is a port: the window opened with a job and no error
QDEBUG : ...::no_sidecar_port_shows_the_error_only() port "65535" is a port: the window opened with a job and no error
QDEBUG : ...::no_sidecar_port_shows_the_error_only() port "  40  " is a port: the window opened with a job and no error
PASS   : StemSplitProgressWindowTest::no_sidecar_port_shows_the_error_only()
QDEBUG : ...::the_finished_job_mutes_only_the_clip_that_was_split() of 10 clips in the song: jobFinished(0) left 0 muted, jobFinished(1) left 1 muted (the split clip; its track and both other clips unmuted), one undo back to 0 muted
PASS   : StemSplitProgressWindowTest::the_finished_job_mutes_only_the_clip_that_was_split()
PASS   : StemSplitProgressWindowTest::cleanupTestCase()
Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 513ms
```

### 2. Only the three files, nothing else
```
$ git diff --stat
 include/StemSplitProgressWindow.h              |  18 ++-
 src/gui/StemSplitProgressWindow.cpp            |  16 ++-
 tests/src/core/StemSplitProgressWindowTest.cpp | 188 ++++++++++++++++++++++++-
 3 files changed, 219 insertions(+), 3 deletions(-)
$ git diff --name-only -- src/core src/tracks src/gui/clips plugins include/StemSplitJob.h include/StemImport.h \
      include/StemBundle.h tests/CMakeLists.txt src/gui/CMakeLists.txt
(empty - core, tracks, the clip views, StemSplitJob, StemImport, StemBundle and both CMake lists are untouched)
```
No new file, no CMake line. The new test slot lives in the existing test file.

### The end-to-end checks (criteria 3, 5, 7, 8, 9, 10)
These need a listening sidecar and real imported stems, which the committed test deliberately does not contain (rule 9).
They were run from a harness that is **not part of the commit**:
`<workspace>/par/scratch-wp1034/Wp1034AcceptanceTest.cpp`, built into the same build dir by temporarily adding one line
`../../scratch-wp1034/Wp1034AcceptanceTest.cpp` to `LMMS_TESTS` (reverted again - `git diff` above shows
`tests/CMakeLists.txt` untouched, and `ctest -N` lists 32 tests without it). It reuses the fake sidecar of
`StemSplitJobTest.cpp` and writes real `stems.json` + stem WAVs, then drives `startStemSplit()` exactly as the menu item
does.
```
$ QT_QPA_PLATFORM=offscreen "$B/tests/Wp1034AcceptanceTest"
PASS   : Wp1034AcceptanceTest::a_real_split_mutes_the_clip_that_was_split()
PASS   : Wp1034AcceptanceTest::one_stem_is_enough_and_a_muted_clip_stays_muted()
PASS   : Wp1034AcceptanceTest::the_mute_comes_after_the_tracks()
PASS   : Wp1034AcceptanceTest::nothing_else_mutes_the_clip()
PASS   : Wp1034AcceptanceTest::a_deleted_clip_or_track_does_not_crash()
PASS   : Wp1034AcceptanceTest::a_window_built_by_hand_mutes_nothing()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 13245ms
```

### 3. A split driven end to end
`a_real_split_mutes_the_clip_that_was_split` - a clip with a real WAV, `LMMS_AI_SIDECAR_PORT` pointed at the fake
sidecar, `startStemSplit()`, a real done snapshot naming a real `stems.json` with two stems:
```
QDEBUG : ...a_real_split_mutes_the_clip_that_was_split() the finished split added 2 stem tracks (bass, drums), hid the
         window and muted exactly: | all clips: original:=muted original:=audible elsewhere:=audible bass:=audible
         drums:=audible
```
Asserted: the song gained exactly the 2 stem tracks (`bass`, `drums`), `window->isVisible()` is false, the split clip's
`isMuted()` is true, and its track, the other clip of its track, the clip of the same file on another track and every
clip of both new stem tracks (plus both new tracks themselves) are unmuted. `one_stem_is_enough_...` repeats it with a
one-stem bundle: one track added, the clip muted. The unit slot shows the same for a `finished` with 1 track
(`jobFinished(1)` left 1 muted out of 10 clips).

### 4. `jobFinished(0)`, a failed job, Cancel, closing, no port
Committed slot (`the_finished_job_mutes_only_the_clip_that_was_split`), through a window from `startStemSplit()`:
`jobFinished(0)` -> 0 of 10 clips muted; the very same window and clip with `jobFinished(1)` -> exactly 1 muted.
Harness (`nothing_else_mutes_the_clip`), all with a real sidecar:
```
QDEBUG : ...nothing_else_mutes_the_clip() the same window: jobFinished(0) left the clip audible, jobFinished(1) muted it
QDEBUG : ...nothing_else_mutes_the_clip() a failed job left the clip audible, added no track and kept the line
         "job j7 failed: model not downloaded"
QDEBUG : ...nothing_else_mutes_the_clip() Cancel with a request out: the clip stayed audible, no track added,
         1 request(s) in all
QDEBUG : ...nothing_else_mutes_the_clip() closing with a request out: the clip stayed audible and no track was added
QDEBUG : ...nothing_else_mutes_the_clip() no usable port: the window sat there 800 ms, the clip stayed audible, no
         track added
```
For Cancel and for closing, the click/`close()` was armed with a `QTimer::singleShot` so it lands inside the client's
nested loop while a request is still out; after everything was pumped out the clip was still unmuted, the song had
gained no track, `hasJob()` was false, the window hidden, and the sidecar had seen exactly the one request that was
already out (nothing armed afterwards). A `startStemSplit()` for a clip that cannot be split still returns `nullptr`
(existing slot), and such a clip is never remembered, so nothing is muted.

### 5. An already muted clip, and nothing else about the clip
`one_stem_is_enough_and_a_muted_clip_stays_muted`: the user's own `setMuted(true)` before the split, then a real split -
afterwards the clip is still muted (`isMuted()` true; never toggled), and `name()`, `startPosition()`, `length()`,
`sampleFile()`, its track, and `readFile(audioFile)` (the WAV's bytes) are all exactly what they were before. Same
assertions in the first harness slot for an unmuted clip, plus `isSolo()` and `getAutoResize()`, and in the committed
slot (`jobFinished(1)` on an already muted clip leaves it muted and puts no second step on the journal - see 8).
Nothing renamed, moved, resized, deleted or recorded: the diff is two statements, one of them `setMuted(true)`.

### 6. Only the clip that was split
Committed slot: one track with two clips of the same sample file, a third clip of that file on a second track.
`jobFinished(1)` mutes the split clip alone - asserted clip by clip, and as a count over the whole song (`1` of 10
clips muted). Harness: the same over a real import, printed in the "all clips:" line quoted under 3.

### 7. The mute comes after the tracks
`the_mute_comes_after_the_tracks`: the done snapshot is answered only 900 ms after the `99%` one, and a listener on
`TrackContainer::trackAdded` records the split clip's state at the very moment each stem track enters the song.
```
QDEBUG : at "99%": 0 stem track(s) in the song, the split clip is audible
QDEBUG : at the moment each stem track appeared: (clip audible, 8 track(s) now), (clip audible, 9 track(s) now)
QDEBUG : after the window hid: 2 stem tracks in the song, the split clip muted
```
The window itself adds no track: the names `addStemTracks`, `loadStemBundle`, `SampleTrack`, `submitJob` and
`jobStatus` appear nowhere in `src/gui/StemSplitProgressWindow.cpp` (grep over the file: no hits).

### 8. One undo, and no second step
Committed slot: `QVERIFY(Engine::projectJournal()->canUndo())` before `undo()`; after it `isMuted()` is false again and
name, position, length, sample file and track of the clip are unchanged. Two `jobFinished(1)` in a row: the clip is
muted, `canUndo()` true, and **one** `undo()` still unmutes it - the second `finished` journalled nothing, because
`setValue()` returns before the checkpoint when the value is unchanged. Harness, end to end:
```
QDEBUG : ...a_real_split_mutes_the_clip_that_was_split() one undo unmuted it again; the song still has 4 track(s)
```
i.e. the two stem tracks the job added stay in the song (track creation is not journalled in LMMS - see the PROPOSE
below).

### 9. A clip or track deleted while the split runs
`m_splitClip` is a `QPointer`, and nothing clears it, so a deleted clip/track is simply null in `jobFinished()`.
Harness, with the job really in flight (the snapshot held open, `delete clip` / `delete track` armed by a
`QTimer::singleShot` mid-flight):
```
QDEBUG : ...a_deleted_clip_or_track_does_not_crash() deleting the clip mid-split: no crash, both stem tracks were
         added anyway
QDEBUG : ...a_deleted_clip_or_track_does_not_crash() deleting the whole track mid-split: no crash, its 2 stem tracks
         were added anyway
```
The deleted clip's own track kept 0 clips, the job still imported, the window hid, and the process exited 0.

### 10. A window built by hand
Committed slot: `StemSplitProgressWindow(new StemSplitJob(1, <that very sample file>), nullptr)` + `jobFinished(4)` ->
nothing muted. Harness (`a_window_built_by_hand_mutes_nothing`): the same with a **real** job against the real fake
sidecar and a real bundle - the track is added, and the clip stays audible:
```
QDEBUG : ...a_window_built_by_hand_mutes_nothing() a hand-built window with a real finished job left the clip audible
```

### 11. The interface, and what the widget code never does
```
$ grep -n "jobFinished\|QPointer<SampleClip>" include/StemSplitProgressWindow.h
114:	void jobFinished( int tracks );
135:	QPointer<SampleClip> m_splitClip;
$ grep -n "m_splitClip" src/gui/StemSplitProgressWindow.cpp
182:	window->m_splitClip = clip;                       <- the one write
227:	if (tracks >= 1 && m_splitClip != nullptr)
229:		m_splitClip->setMuted(true);
$ grep -n "toggleMute\|addJournalCheckPoint\|saveJournallingState\|journallingObject\|ProjectJournal\|setMutedBeforeSolo\|Track::setMuted\|addStemTracks\|loadStemBundle\|SampleTrack\|submitJob\|jobStatus\|QProcess\|launchSidecar\|QThread\|QtConcurrent\|std::thread" src/gui/StemSplitProgressWindow.cpp
(no output)
$ git grep -n jobFinished -- src include tests
include/StemSplitProgressWindow.h:114:	void jobFinished( int tracks );
src/gui/StemSplitProgressWindow.cpp:109:		connect(m_job, &ai::StemSplitJob::finished, this, &StemSplitProgressWindow::jobFinished);
src/gui/StemSplitProgressWindow.cpp:215:void StemSplitProgressWindow::jobFinished(int tracks)
(+ the test's own calls)   - the connect is unchanged; nothing else called the old slot
```
No `Track::setMuted`, no mixer call, no track-adding call, no journalling call of any kind in the widget code.

### Notes
* One off-screen widget caveat worth knowing for anyone re-running the harness: a `TrackContainer::trackAdded`
  listener must be disconnected before its slot returns - the song outlives the slot, and a lambda writing to a slot
  local `QStringList` afterwards corrupts it (that is what a `std::bad_alloc` in an early version of the harness was;
  it was a harness bug, not product code, and the same harness under `gdb -ex "catch throw"` pointed at the harness
  frame only).
* `jobFinished(int)` is a slot, so a queued/direct signal connection from `StemSplitJob::finished(int)` reaches it
  unchanged - the constructor's `connect` needed no edit.

### PROPOSE
* `PROPOSE: journalling track creation` - undo after a real split behaves as specified here (one undo unmutes, the
  stem tracks stay), but it is asymmetric from the user's point of view: they cannot get rid of the new tracks. While
  checking criterion 8 I also saw that importing a bundle pushes journal checkpoints of its own (in the harness, an
  `undo()` right after a one-stem import popped one of those rather than the user's mute). That is upstream LMMS
  behaviour, out of scope for this package, and it does not affect the mute's own single undo step - but a future
  "undo the whole split" needs journalled track creation first.
