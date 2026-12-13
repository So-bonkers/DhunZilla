---
id: WP-1065
title: "Sing to notes" analyses the clip's whole audible range on a worker thread behind a progress window with Cancel, and offers the piano roll's note values, triplets and 5/7/9 per beat as grids
phase: C
status: ready
depends_on: [WP-1049]
estimate_agent_hours: 3
human_review: none
touches: [include/SingToNotesWindow.h, src/gui/SingToNotesWindow.cpp, tests/src/core/SingToNotesWindowTest.cpp]
---

## Context - why this exists

`Sing to notes` (WP-1049, on `main`: `include/SingToNotesWindow.h`, `src/gui/SingToNotesWindow.cpp`,
`tests/src/core/SingToNotesWindowTest.cpp`) measures a sample clip and opens a window with the notes. The owner tried it
on a 103 s vocal stem: **the notes stopped after 30 s**. That is WP-1049's deliberate cap - the whole analysis runs
synchronously on the GUI thread, and measuring a whole 365 s stem there would freeze LMMS for seconds. This package
removes the cap by moving the analysis off the GUI thread, and replaces the three grid choices by the ones a musician
expects. Read the three files above first; everything they do that this task does not change stays exactly as it is.

What is already there (call it, change nothing of it):

- The four analysis functions the action calls - `estimatePitchTrack()` (`include/EstimatePitchTrack.h`),
  `notesFromPitchTrack()` (`include/NotesFromPitchTrack.h`), `pitchBendCurves()` (`include/PitchBendCurves.h`) and
  `noteVelocitiesFromLoudness()` (`include/NoteVelocitiesFromLoudness.h`) - are pure functions of their arguments: no
  static or global state, no `Engine`, no Qt object, and **no FFTW plan** (plain YIN and RMS in double; verified in
  their `.cpp` files: no `fftw`, no `static` data, no `Engine` include). So they may run on any thread. `estimatePitchTrack()`
  has **no progress hook and no cancel hook**.
- `quantizeNotes()` (`include/QuantizeMidiNotes.h`): grid step `gridBeats * 60.0 / bpm` seconds, lines at whole
  multiples of the step from time 0, at strength 1 a start becomes exactly the nearest line.
- `addNoteTrack()` (`include/NoteImport.h`) puts each start at `llround( start * ticksPerSecond )` ticks,
  `ticksPerSecond = 192 * tempo / 240` - 48 ticks per beat (a beat is a quarter note).
- `Sample::shareBuffer()` (`include/Sample.h`) returns the clip's audio as `std::shared_ptr<const SampleBuffer>`. A
  `SampleBuffer` is never changed once built (the clip only ever *replaces* its pointer, e.g. in `setSampleFile()`), so
  a copy of that `shared_ptr` keeps exactly those frames alive and readable from any thread, even after the clip has a
  new sample or is deleted. This is what the worker holds - **no copy of the frames**: a 6-minute 48 kHz stereo clip is
  6 * 60 * 48000 frames * 8 bytes = 138,240,000 bytes (about 132 MiB), and holding the shared buffer costs 0 bytes more.
- `SidecarProgressWindow` (`include/SidecarProgressWindow.h`, WP-1055) is the progress window of **sidecar** jobs: a
  Start button, a percent line fed by a job object's `progress(int)` signal, and a job polled over HTTP with
  `setPollInterval()`. It does not fit here: this analysis has no Start step, reports no percent (no hook), and is no
  QObject job. Do not use or change it; the progress window below is a small private widget of `SingToNotesWindow.cpp`.

Measured on the reference (aarch64 GX10, release build) - verify it yourself:

- Analysis time (trigger until the window is open): **14.4 s** for the slowest of the three 365 s hold-out stems
  (Root84 `2_Bass`, 44100 Hz, 324.6 s analysed from its first sound at 40.5 s; `1_Lead` 12.2 s, `5_Acid` 8.9 s), 3.6 s
  for a 96 s stem, about 6.8 s for a generated 150 s 48000 Hz clip. Meanwhile a 10 ms `QTimer` on the GUI thread was
  never more than 13 ms apart, and `startSingToNotes()` itself returned in at most 10 ms (0 ms after the first call).
- Results: on all 14 hold-out recordings of the real-run bar the window's notes and velocities are bit-identical to
  the four calls made once on the whole audible range from the first sound (the one-call recomputation); all 7
  Root84/Popsip stems longer than 90 s get notes after 60 s (last notes at 89.4 to 360.6 s; WP-1049 stopped 30 s after
  the first sound).

## Spec - normative (this task file is the contract)

### Files (exactly these 3, plus this task file; stage no others)

| file | what changes |
|---|---|
| `include/SingToNotesWindow.h` | three new public static functions (below) and the doc comments that mention the old behaviour |
| `src/gui/SingToNotesWindow.cpp` | the worker, the progress window, the new grids; the 30 s cap goes |
| `tests/src/core/SingToNotesWindowTest.cpp` | updated to the asynchronous action and the new grids; slots below |

No CMake list changes (no new file), no new dependency (`QThreadPool`, `QTimer`, `QElapsedTimer`, `QProgressBar` are
Qt Core / Widgets, already linked). Size: the reference changes 304 source lines (243 added, 61 removed; tests not counted); the cap is 600.

### 1. The interface

The class keeps WP-1049's whole public interface unchanged (constructor, getters, `notesToAdd()`, `curvesToAdd()`,
`canSingToNotes()`, `addSingToNotesAction()`, `startSingToNotes( SampleClip* clip, QWidget* parent )` with the same
signature, `addTrack()`, `closeEvent()`). Add exactly these three public static functions:

```cpp
//! The progress window of the clip's running analysis, or nullptr.
static QWidget* analysisWindow( SampleClip* clip );
//! The clip's window that has not added its track yet, or nullptr.
static SingToNotesWindow* windowOf( SampleClip* clip );
//! The grid of combo index `index` in beats (quarter notes); 0.0 outside 0..10.
static double gridBeats( int index );
```

`analysisWindow( nullptr )` and `windowOf( nullptr )` return nullptr. `windowOf( clip )` is the window that WP-1049's
"one window per clip" rule shows again (opened for that clip, still alive, not yet added its track), else nullptr.

### 2. `startSingToNotes( clip, parent )` - in this order

1. `canSingToNotes( clip )` false -> return `nullptr`; nothing starts, nothing opens.
2. **The clip has an open window** (`windowOf( clip )` not null): `show()` and `raise()` it and return it - exactly
   WP-1049's rule; no analysis.
3. **The clip's analysis is running** (`analysisWindow( clip )` not null): `show()` and `raise()` that progress window
   and return `nullptr`. No second job is started.
4. Otherwise **start an analysis** and return `nullptr`:
   - **On the GUI thread, now**, read everything the clip and the song say, exactly as WP-1049 did: the shared buffer
     `clip->sample().shareBuffer()`, `rate = clip->sample().sampleRate()`, `size = clip->sample().sampleSize()`, the
     audible range `first` / `end` (WP-1049's formulas, unchanged, with `framesPerTick = Engine::framesPerTick( rate )`),
     `ticksPerSecond = DefaultTicksPerBar * Engine::getSong()->getTempo() / 240.0`, the clip's
     `startPosition().getTicks() + std::max( 0, offset )` and the track name `clip->getName() + " (sung)"`. Changes to
     the clip's position, offset, length, sample or the song's tempo **after** this moment do not change this analysis.
   - Show the **progress window** (3.) for the clip and remember it as the clip's running analysis.
   - Hand **one** task to `QThreadPool::globalInstance()->start( ... )` (the only thread API used; no `QThread`, no
     `std::thread`, no `std::async`, no `QtConcurrent`). The task gets only copies: the `shared_ptr` of the buffer,
     `first`, `end`, `rate`, and a `std::shared_ptr` to a result object it fills. It never touches the clip, the song,
     a track, a widget or `Engine`. It does, in this order (WP-1049's steps 4-6 without the cap):
     - `sound` = the first frame in `first .. end - 1` with `std::abs( left ) >= 1.0f / 1024.0f || std::abs( right ) >= 1.0f / 1024.0f`;
       none -> no notes (none of the four functions is called).
     - `frames = end - sound` - **the whole rest of the audible range, no cap**;
       `track = estimatePitchTrack( data + sound, frames, rate )` (`data = buffer->data()`); refused -> no notes.
     - `notes = notesFromPitchTrack( *track, 100.0, 0.05, 0.05 )`, `curves = pitchBendCurves( *track, notes )`,
       `velocities = noteVelocitiesFromLoudness( data + sound, frames, rate, notes )`; note `i` gets `(*velocities)[i]`
       unless refused.
     - Each function is called **once** on those frames (no chunks): the result is bit-identical to calling them in one go.
     - Then it marks the result done with a `std::atomic<bool>` stored with `std::memory_order_release` - the last
       thing it writes.
   - **The GUI thread learns of the end by polling**: a `QTimer` that is a child of the progress window, every **50 ms**,
     reads the flag with `std::memory_order_acquire`. When it is set: the progress window is finished (3.: it leaves the
     registry, hides and is deleted later), then - only if the clip is still alive (a `QPointer<SampleClip>`) - every
     note's `start` gets `shift = double( clipTicks ) / ticksPerSecond + double( sound - first ) / rate` added (the
     values read in step 4, WP-1049's formula), the curves stay as they are, and
     `new SingToNotesWindow( notes, curves, trackName, parent )` is built, remembered as the clip's window, connected
     to the clip's `destroyed` exactly as WP-1049 does, and `show()`n. That includes the window that found nothing
     (`No notes found.`).

`startSingToNotes()` never waits for the worker (no `waitForDone`, no `exec`, no busy loop): it returns at once.

### 3. The progress window

A `QWidget` (never a `QDialog` or `QProgressDialog`, never modal, no `WA_DeleteOnClose`), parented to `parent`,
`setWindowFlags( Qt::Window )`, title `tr( "Sing to notes" )` (use `SingToNotesWindow::tr` from a helper class), a
`QVBoxLayout` with exactly these three children in this order:

- one `QLabel` with the text `tr( "Analysing... %1 s" )` where `%1` is the whole seconds since the analysis started
  (`int( elapsed_ms / 1000 )`): `Analysing... 0 s` when it opens, updated on every 50 ms tick (`Analysing... 1 s` after one second);
- one `QProgressBar` with range `0 .. 0` (Qt's busy indicator: there is no percent to show);
- one `QPushButton` `tr( "Cancel" )`.

These are its only label, progress bar and push button; it is not a `SingToNotesWindow`. **Cancel** (the button) and
**closing** it (its `closeEvent`) do the same: stop its timer, leave the registry at once (`analysisWindow( clip )` is
nullptr right after the click), `hide()`, `deleteLater()`. The worker cannot be stopped; it runs to its end and its
result is dropped (the timer that would read it is gone). Nothing opens, nothing is added; the next
`Sing to notes` on that clip starts a new analysis.

### 4. Lifetime while the analysis runs (each must be safe, and is probed)

- **The clip is deleted** (which includes `Song::clearProject()`, closing or replacing the project): the clip's
  `destroyed` signal finishes the progress window as Cancel does, at once (it is gone as soon as the deferred delete
  has run, long before the worker ends); no window opens afterwards (the `QPointer` guard
  checks again), nothing is added.
- **The parent widget is deleted**: the progress window (its child) goes with it and with it the timer; no window opens;
  `analysisWindow( clip )` is nullptr (its `QPointer` is null; erase stale entries when you meet them) and the next
  trigger starts a new analysis.
- **The clip gets another sample** while it is analysed: the worker still holds the old buffer and the result is the
  old audio's - exactly what was there at the trigger.
- **LMMS quits**: the worker owns everything it reads; the global thread pool waits for it when the application
  object goes (at most the rest of one analysis), and its result is dropped. No crash.
- A **second trigger** on the same clip shows the running progress window (2.3); another clip gets its own analysis.

### 5. The grids

The combo box holds exactly these 11 items, in this order, each `tr( "..." )`:
`"1/4"`, `"1/8"`, `"1/16"`, `"1/32"`, `"1/64"`, `"1/4T"`, `"1/8T"`, `"1/16T"`, `"5 per beat"`, `"7 per beat"`, `"9 per beat"`.
The old items (`1/4 beat`, `1/8 beat`, `1/16 beat`) are gone. The current index at start is **2** (`"1/16"`, the
default). `gridIndex()` still returns the combo's current index. `gridBeats( index )` returns, for index 0 .. 10:

| index | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| label | 1/4 | 1/8 | 1/16 | 1/32 | 1/64 | 1/4T | 1/8T | 1/16T | 5 per beat | 7 per beat | 9 per beat |
| beats | `1.0` | `0.5` | `0.25` | `0.125` | `0.0625` | `2.0 / 3.0` | `1.0 / 3.0` | `1.0 / 6.0` | `1.0 / 5.0` | `1.0 / 7.0` | `1.0 / 9.0` |

(a beat is a quarter note - LMMS's 48 ticks; the values are those double expressions, compared with `==`) and `0.0`
for any other index. `notesToAdd()` is `quantizeNotes( notes, tempo now, gridBeats( gridIndex() ), strength / 100.0 )`,
an empty vector if it refuses - everything else of WP-1049's 3.4 unchanged.

Rounding, stated so nobody "fixes" it: `quantizeNotes()` works in seconds, so at strength 100 every start is exactly on
its line in seconds (within 1e-9 s of `k * gridBeats * 60 / bpm`). `addNoteTrack()` then rounds to whole ticks: a
line is `k * gridBeats * 48` ticks - whole numbers for the first eight grids (48, 24, 12, 6, 3, 32, 16, 8 ticks;
`1/4T` gives e.g. 31.999999999999996 and rounds to 32), but **9.6, 6.857... and 5.333... ticks** for 5, 7 and 9 per
beat, so after `Add track` those starts lie within half a tick of the exact line. Do not round the grid to ticks.

### 6. Everything else of WP-1049 stays

The menu item, the gate, the window's words and controls (`Notes: N`, `No notes found.`, `Quantize: N%`, the slider,
`Pitch bends`, `Add track`), `curvesToAdd()`, `addTrack()` (one track once; then the window leaves the registry and the
next trigger analyses again), the velocities measured before quantizing, the curves relative to each note, "nothing
changes before Add track", "one window per clip", "closing only hides", and the window going away with its clip, its
parent and a cleared song. `deleteLater` is now used for the result window (WP-1049's clip connection) and for the
progress window.

### Your own test (`tests/src/core/SingToNotesWindowTest.cpp`)

Keep it a QtTest `SingToNotesWindowTest` as now. Since the window now comes later, write a helper that calls
`startSingToNotes()`, returns its answer when it is a window, else calls `QThreadPool::globalInstance()->waitForDone()`
(allowed in the **test**, never in the window code) and processes events (`QTest::qWait`) until
`analysisWindow( clip )` is nullptr, then returns `windowOf( clip )`. Slots (these names exactly):
`the_item_is_present_and_disabled_for_a_clip_with_no_sample`, `the_window_shows_the_count_and_the_controls_start_at_their_defaults`
(now the 11 grid labels), `the_analysis_starts_at_the_first_sound_and_has_no_cap` (replaces `..._lasts_30_seconds`: notes
at 2, 33 and 70 s of a 72 s file are three notes), `an_offset_clip_measures_its_audible_range_and_places_notes_at_the_clip`,
`no_notes_shows_one_message_and_a_disabled_button`, `strength_and_grid_decide_the_starts_at_the_project_tempo` (all 11
grids and `gridBeats()`), `add_track_adds_one_track_named_after_the_clip_and_only_once`,
`one_window_per_clip_that_goes_away_with_the_clip`, `the_analysis_runs_off_the_gui_thread_behind_a_progress_window`,
`cancel_and_a_deleted_clip_open_nothing`, `pitch_bends_become_each_notes_own_detuning`,
`the_detuning_survives_save_and_reload`, `add_note_track_without_curves_writes_no_detuning`.

### Worked examples (measured on the reference, 125 bpm = 100 ticks per second)

- A 48000 Hz clip of 150 s: WP-1049's hummed line at 10 s, then tones keyed 62, 67, 71 at 45, 75 and 140 s - **11
  notes**, the last at about 140.0 s, key 71 (WP-1049 found 8). `startSingToNotes()` returns `nullptr`, the progress
  window reads `Analysing... 0 s` and one second later `Analysing... 1 s`; the window opens after about 6.8 s.
- 8000 Hz, 100 s, tones at 5, 35, 65 and 95 s: **4 notes**. 40 s of zeros, the hummed line, and a tone 70 s after the
  first sound: **9 notes**, the first at about 40.6 s.
- Cancel on that 150 s clip: `analysisWindow( clip )` is nullptr at once; after the worker has ended no window exists
  and the song has as many tracks as before.
- At 125 bpm, strength 100: note starts 0.113, 0.401, 1.07, 2.3333, 3.71 s become, on `1/4T` (step 0.32 s), 0.0, 0.32,
  0.96, 2.24, 3.84 s; on `5 per beat` (step 0.096 s) 0.096, 0.384, 1.056, 2.304, 3.744 s.

## Acceptance criteria

- [ ] `lz_build.sh "$PWD" --test` is warning-free and every unit test passes, including `SingToNotesWindowTest` with
      every slot named above; `lmms render data/projects/demos/Ashore.mmpz` still works.
- [ ] `startSingToNotes()` returns at once; the analysis runs as one `QThreadPool::globalInstance()` task on a shared
      buffer; the GUI thread is never blocked by it (a 10 ms timer is never 100 ms late); the window opens when it ends.
- [ ] No 30 s cap: notes, velocities and curves equal the four calls made once on the whole audible range from the
      first sound; clip, tempo and audio are those of the moment of the trigger.
- [ ] The progress window: title, `Analysing... N s`, busy bar, `Cancel`; Cancel/close drops the result; clip deleted,
      parent deleted or song cleared during the analysis opens nothing and adds nothing; a second trigger shows the same
      progress window.
- [ ] The 11 grids with their labels, order, default index 2 and `gridBeats()`; strength 100 puts every start on its
      line in seconds, within one tick after `Add track`.
- [ ] Everything of WP-1049 listed in 6. still holds.

## Real-run bar

Gate needs-run (set by the planner before any scoring; the planner runs it, not the agent): the planner runs the
built commit through the real entry point (`startSingToNotes()` on a real sample clip, waiting for the analysis to
finish) on the Surrender lead (`data/projects/shorties/Surrender-Main.mmpz` rendered by `lmms rendertracks`) and the 14
WP-1039 recordings listed in `agent-build-kit/loop-lmms/e2e/bars/WP-1049.sh` (the hold-out set: never used while
tuning), each at its own sample rate. **PASS when on
15 of 15**: the window's notes, velocities and curves equal the one-call recomputation over the whole audible range
from the first sound (no cap); on each of the 5 Root84/Popsip stems longer than 90 s at least one note starts after
60 s of song time; the GUI thread's event loop never stalls more than 100 ms during an analysis (measured); every grid
at strength 100 puts every start on its grid line in seconds (exact to 1e-9 s) and within one tick after Add track;
Add track with pitch bends adds one track whose detuning equals the curves (as WP-1049's bar); and the longest stem
(365 s) finishes within 1.5x the analysis time stated above (14.4 s, so at most 21.6 s). **PLUS** a
click-through in the real LMMS GUI on a virtual display (`agent-build-kit/loop-lmms/e2e/gui.sh`) on a clip longer than
90 s: the progress window shows, the Sing to notes window opens with the notes, the grid combo lists the 11 choices,
Add track adds a track whose notes reach past 60 s.

## Out of scope - do NOT touch

* `EstimatePitchTrack.*`, `NotesFromPitchTrack.*`, `PitchBendCurves.*`, `NoteVelocitiesFromLoudness.*`,
  `QuantizeMidiNotes.*`, `NoteImport.*`, `Sample.*`, `SampleBuffer.*`, `SampleClip.*`, `SampleClipView.cpp`,
  `SidecarProgressWindow.*` and every CMake list - call them, change nothing.
* A percent progress, chunked analysis, stopping the worker mid-way, caching results, a second analysis per clip.
* Other grids, a "straight/triplet" switch, snapping to ticks, editing notes afterwards.

## Git

* Branch `wp-1065-sing-notes-background` from `main`.
* One commit, message exactly: `WP-1065: "Sing to notes" analyses the whole clip off the GUI thread with progress and Cancel; note-value, triplet and 5/7/9 grids`
* Stage the 3 paths and this task file explicitly (never `git add -A`). **Do not push or merge.**

---

## Handoff report - completed by the agent

### What I did
- `include/SingToNotesWindow.h`: added `analysisWindow()`, `windowOf()`, `gridBeats()` and updated the doc comments.
- `src/gui/SingToNotesWindow.cpp`: `startSingToNotes()` reads clip/song state on the GUI thread, shows a private
  `AnalysisProgress` widget (label `Analysing... N s`, busy `QProgressBar` 0..0, `Cancel`; 50 ms `QTimer` child) and
  starts one `QThreadPool::globalInstance()` task holding the shared buffer; the task fills a shared result and sets a
  `std::atomic<bool>` with release as its last write; the timer polls with acquire, finishes the progress window and
  (if the `QPointer<SampleClip>` is alive) opens the `SingToNotesWindow` with the shifted notes. The 30 s cap is gone.
  11 grids and `gridBeats()`; `notesToAdd()` uses it.
- Tests updated to the asynchronous action (`startAndWait` helper), 11 grids, no-cap test, and two new slots
  (progress window, cancel/deleted clip/deleted parent).

### Decisions
- Progress widget is a non-Q_OBJECT class in the anonymous namespace (uses `SingToNotesWindow::tr`), so no moc include.
- Cancel, close and the clip's `destroyed` all call one idempotent `finish()`; the registry entry is erased only if it is that window.
- The grid "half way" test now uses index 2 (1/16), since index 0 is now 1/4 (one beat).

### Acceptance evidence
- `lz_build.sh WP-1065 --test --out b1065`: exit 0; `grep -ci "warning:" b1065/lz_build.log` -> 0.
- `QT_QPA_PLATFORM=offscreen ctest` in `b1065/tests`: `100% tests passed, 0 tests failed out of 51`;
  `./SingToNotesWindowTest`: 15 PASS lines (13 spec slots + initTestCase/cleanupTestCase), Totals 0 failed.
- `lmms render data/projects/demos/Ashore.mmpz -f wav -o a.wav`: Loading project... Done.
- Not run by me (planner's real-run bar): the 15-recording real runs, timing of the 365 s stem, GUI click-through.
