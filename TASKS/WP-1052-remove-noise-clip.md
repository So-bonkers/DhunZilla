---
id: WP-1052
title: "Remove noise" in a sample clip's context menu - an amount slider and Apply, the cleaned audio as a new clip on a new track, the original muted
phase: C
status: ready
depends_on: [WP-1051, WP-1027, WP-1034, WP-1062]
estimate_agent_hours: 1.5
human_review: none
touches: [include/RemoveNoiseWindow.h, src/gui/RemoveNoiseWindow.cpp, src/gui/clips/SampleClipView.cpp, src/gui/CMakeLists.txt, tests/src/core/RemoveNoiseWindowTest.cpp, tests/CMakeLists.txt, src/gui/SimilarSamplesWindow.cpp]
---

## Context - why this exists

`dz/docs/PLAN.md`, section 3, **Noise removal (T1)**, step 2: the user right-clicks a **sample** clip, chooses
**Remove noise**, picks how much noise to take out, presses **Apply**, and gets the cleaned audio as a new clip
while the original is kept and muted (the plan's rule for every AI result: a new clip, the original kept, muted).
The cleaning itself is already on `main` - WP-1051, `include/ReduceNoise.h`:

```cpp
LMMS_EXPORT auto reduceNoise(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, double amountDb) -> std::optional<std::vector<SampleFrame>>;
```

It returns exactly `frames` cleaned frames, or `std::nullopt` when it refuses (fewer than 2048 frames, an amount
outside 0-60, a rate of 0 or less, a NaN/infinite sample). It needs no engine and no GUI. This package is the GUI side
only: the menu item, one small window, writing the result to a file, and putting that file into the song. It adds
**no** signal processing of its own.

Existing code - read it first, reuse it, do not change it:
- `include/ReduceNoise.h` / `src/core/ReduceNoise.cpp` (WP-1051): above. It makes its FFTW plans inside the call.
- `include/DetectTempoWindow.h` / `src/gui/DetectTempoWindow.cpp` (WP-1027): **the model for this window** - a
  `Qt::Window`, non-modal, closing only hides it, the window never destroys itself, an answer applied at most once
  (`m_applied`), its menu helper `addDetectTempoAction()` and its public clip gate `canDetectTempo(clip)` (a clip with a
  sample file whose sample is not empty). Your gate **is** that function: call it, do not copy it.
- `src/gui/StemSplitProgressWindow.cpp`, `jobFinished()` (WP-1034): how the original clip is muted after a split -
  `clip->setMuted(true)` on the clip's own model, which journals the old value itself, so one undo unmutes it; the clip
  is held in a `QPointer<SampleClip>` so that a clip deleted meanwhile is simply null.
- `src/core/StemImport.cpp`: `writeStemResidual()` writes a stereo 32-bit float WAV with libsndfile
  (`SF_FORMAT_WAV | SF_FORMAT_FLOAT`, `sf_open_fd` on a `QFile`, `sf_writef_float`) and removes a half-written file;
  `addSampleTrackWithOwnChannel()` shows `Track::create(Track::Type::Sample, song)` + `createClip()` + `setSampleFile()`.
  Both are examples to read; `addSampleTrackWithOwnChannel()` is file-local there, so write your own few lines.
- `include/SampleClip.h`, `include/Clip.h`: `sample().buffer()` (a `const SampleBuffer&` with `data()`, `size()`,
  `sampleRate()` - the rate of the file as loaded, never resampled to the engine rate), `sampleFile()` (may be the
  shortened `prefix:path` form: resolve it with `PathUtil::toAbsolute()`), `startPosition()`, `length()`,
  `startTimeOffset()`, `getAutoResize()` / `setAutoResize()`, `changeLength()`, `setStartTimeOffset()`, `isMuted()` /
  `setMuted()`.
- `src/gui/clips/SampleClipView.cpp`, `constructContextMenu()`: where the other items are added.
- `include/Song.h`: `projectFileName()` - empty while the project has never been saved.
- `tests/src/core/DetectTempoWindowTest.cpp`: the widget-test set-up (`Engine::init(true)` / `Engine::destroy()`,
  16-bit WAV fixtures in a `QTemporaryDir`, `Track::create` + `createClip` + `setSampleFile`).

## Spec - normative

Everything is in namespace `lmms::gui`, LMMS style (tabs, brace style of the surrounding files). No new dependency
(libsndfile is already linked), nothing under `plugins/`, nothing in a submodule.

### 1. Files and build lines
New: `include/RemoveNoiseWindow.h`, `src/gui/RemoveNoiseWindow.cpp`, `tests/src/core/RemoveNoiseWindowTest.cpp`.
Modified: `src/gui/clips/SampleClipView.cpp`, `src/gui/CMakeLists.txt`, `tests/CMakeLists.txt`, and - for the separate
addition at the end, "Also: Similar samples window sizing" - `src/gui/SimilarSamplesWindow.cpp`. Nothing else - no doc,
no other source. `src/gui/CMakeLists.txt` and `tests/CMakeLists.txt` each get **exactly one** new line, in the list's own
sorted position: `gui/RemoveNoiseWindow.cpp` and `src/core/RemoveNoiseWindowTest.cpp`. The four modified files only
**gain** lines (no existing line changed or removed). `include/ReduceNoise.h`, `src/core/ReduceNoise.cpp`,
`include/DetectTempoWindow.h`, `src/gui/DetectTempoWindow.cpp`, `include/SampleClip.h`, `src/core/SampleClip.cpp`,
`include/Clip.h`, `src/core/Clip.cpp`, `include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp` and `include/SimilarSamplesWindow.h`
stay byte-identical. Keep the whole change (both parts) under **560 changed source lines** (files under `tests/` do not count); brief
comments are enough.

### 2. The interface - exact
`include/RemoveNoiseWindow.h`: include guard `LMMS_REMOVE_NOISE_WINDOW_H`, and in namespace `lmms::gui`

```cpp
class LMMS_EXPORT RemoveNoiseWindow : public QWidget
{
	Q_OBJECT
public:
	static constexpr int DefaultAmountDb = 20;

	RemoveNoiseWindow( SampleClip* clip, QWidget* parent = nullptr );

	int amountDb() const;
	void setAmountDb( int db );
	QString amountText() const;
	QString messageText() const;
	bool isApplied() const;

	static void addRemoveNoiseAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static RemoveNoiseWindow* startRemoveNoise( SampleClip* clip, QWidget* parent );
	static QString outputFileFor( const QString& sampleFile, const QString& projectFile );

public slots:
	void applyNoiseRemoval();

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	... yours (hold the clip in a QPointer<SampleClip>) ...
};
```

Those names, types and signatures are what the tests call. Forward-declare `QLabel`, `QMenu`, `QPushButton` and
`QSlider` **outside** `namespace lmms` (inside it they would shadow the Qt classes), `lmms::SampleClip` inside.
- `amountDb()` is the slider's value; `setAmountDb(db)` sets the slider (so a value outside 0..60 ends up clamped to
  0 or 60, the slider's own behaviour).
- `amountText()` is the amount label's text, `messageText()` the message label's text (empty while there is nothing to
  report), `isApplied()` is true once this window's Apply has succeeded (rule 7).

### 3. The menu item
`addRemoveNoiseAction(menu, clip, parent)` adds **one** item whose text is exactly `Remove noise` (through `tr()`) and
returns nothing; a null `menu` is left alone. The item is added for every clip and is enabled exactly when
`DetectTempoWindow::canDetectTempo(clip)` is true - so it is **disabled** for a clip with no sample (no file, a null
clip, a sample that lives only in memory). Adding it does nothing else: no window, no file, no track. Triggering it
calls `startRemoveNoise(clip, parent)`.
`SampleClipView::constructContextMenu()` calls it exactly once, as
`RemoveNoiseWindow::addRemoveNoiseAction(cm, m_clip, this);`, after the existing
`DetectSampleKeyWindow::addDetectKeyAction(cm, m_clip, this);` line (a `cm->addSeparator();` before it is welcome),
with `#include "RemoveNoiseWindow.h"` added.

### 4. Opening the window
`startRemoveNoise(clip, parent)`: if `DetectTempoWindow::canDetectTempo(clip)` is false, return `nullptr` (no window).
Otherwise `new RemoveNoiseWindow(clip, parent)`, `show()` it and return it. Opening cleans nothing, writes nothing and
changes nothing in the song; every trigger opens a new, independent window.

### 5. The window (the same window rules as `DetectTempoWindow`)
Title `Remove noise` (through `tr()`), `setWindowFlags(Qt::Window)`, non-modal - never `setWindowModality`, `exec()`,
`QMessageBox` or `QDialog`. Its layout (one `QVBoxLayout`, nothing else in it) holds, top to bottom, exactly:
1. the amount `QLabel`, text `Amount: <n> dB` (through `tr()` as `tr("Amount: %1 dB")`), always showing the slider's
   current value - `Amount: 20 dB` at the start;
2. one horizontal `QSlider`, range **0..60** (dB, the range `reduceNoise()` accepts), step 1, value
   `DefaultAmountDb` (**20**) at the start;
3. the message `QLabel`, empty at the start, visible even while empty, `Qt::PlainText`;
4. one `QPushButton` with the text `Apply` (through `tr()`), connected to `applyNoiseRemoval()`.
`closeEvent()` only hides the window and accepts the event; the window never destroys itself (no
`WA_DeleteOnClose`, no `deleteLater()`, no `delete this`) - after a close, an Apply, or an error it is still a child of
`parent` and can be shown again. Closing applies nothing.

### 6. The output file - path rule, never overwriting
`outputFileFor(sampleFile, projectFile)` returns the path the cleaned audio is written to; `sampleFile` is an absolute
path. With `B` = `QFileInfo(sampleFile).completeBaseName()` (everything before the **last** dot: `take.01.wav` gives
`take.01`, `Voice.FLAC` gives `Voice`):
- the folder `D` is the folder of the project file (`QFileInfo(projectFile).absolutePath()`) when `projectFile` is not
  empty; when it is empty (a project never saved), the folder of the sample file;
- the first candidate is `D/B-denoised.wav`; while the candidate exists (`QFileInfo::exists()` - any entry, a file or
  a directory), the next one is `D/B-denoised-2.wav`, then `-3`, `-4`, ... with no upper limit. The first that does
  not exist is returned. (Nothing is created by this function.)
`applyNoiseRemoval()` calls it as
`outputFileFor(PathUtil::toAbsolute(clip->sampleFile()), Engine::getSong()->projectFileName())`. The file is created
so that an existing file is **never** opened for writing or truncated (open the `QFile` with
`QIODevice::WriteOnly | QIODevice::NewOnly`).

### 7. Apply - in this order
`applyNoiseRemoval()`:
1. If this window has already applied successfully, do nothing at all (no message, no file, no track). **Apply works
   once per window.** (Another window on the same clip is a separate, second Apply.)
2. If the clip is gone (deleted - the `QPointer` is null) or `DetectTempoWindow::canDetectTempo(clip)` is now false:
   message `The clip has no sample any more.` and stop.
3. Run, **on the calling (GUI) thread**, `reduceNoise(buffer.data(), buffer.size(), buffer.sampleRate(), amountDb())`
   on the clip's whole sample buffer `buffer = clip->sample().buffer()` (all its frames, at its own sample rate - not
   only the part the clip plays, not resampled). No answer (`std::nullopt`): message
   `No noise removed: the sample is too short or cannot be cleaned.` and stop.
4. Path from rule 6. Write the answer to it as a **stereo, 32-bit IEEE float WAV** (`SF_FORMAT_WAV | SF_FORMAT_FLOAT`)
   at `buffer.sampleRate()`, exactly the frames `reduceNoise()` returned, left/right as returned, so the file read back
   is bit-identical to the answer. If the file cannot be created or not completely written: remove anything that was
   written, message `Could not write the cleaned file: <path>` - `tr("Could not write the cleaned file: %1").arg(path)`
   with the absolute path from rule 6 - and stop.
5. Append a new sample track to the song: `Track::create(Track::Type::Sample, Engine::getSong())` (it goes after all
   existing tracks), named `QFileInfo(path).completeBaseName()` (e.g. `take.01-denoised-2`), its mixer channel set to the
   original clip's track's channel (`mixerChannelModel()->value()` of the original's `SampleTrack`). It holds exactly one
   clip: `createClip(original->startPosition())`, then `setSampleFile(path)`, then the original's
   `getAutoResize()`, `length()` (via `changeLength()`) and `startTimeOffset()` - so the new clip starts where the
   original starts, is as long, and plays the same stretch of audio. The new track and clip are not muted.
6. Mute the original clip: `setMuted(true)` on it (as WP-1034 does). Nothing else about the original changes: same track,
   position, length, start offset, auto-resize, name, sample file and sample buffer; the audio file it plays is not
   touched.
7. Clear the message, remember that this window has applied (`isApplied()` true from now on), and `hide()`.
Steps 5 and 6 may be done in either order; everything else in exactly this order. So **an error changes nothing**: after
any of the three messages there is no new file, no new track, the original is not muted, nothing is journalled, the
window stays visible with Apply usable, and a later Apply in the same window tries again from step 1 (e.g. after the
folder became writable).

The previous message is replaced, never appended to: the message line shows one message at a time.

**Threading.** Apply blocks the GUI thread while `reduceNoise()` runs; there is no worker thread, so no FFTW plan is
ever made off the GUI thread - safe whether or not `LMMS_HAVE_FFTW3F_THREADS` is defined. Measured on the reference:
about 0.17 s for a 32 s stereo file at 44.1/48 kHz and **2.9 s for 10 minutes of stereo 48 kHz** (the worst case
considered acceptable for a one-off action). `src/gui/RemoveNoiseWindow.cpp` mentions none of `QThread`,
`QtConcurrent`, `std::thread`, `std::async`, `std::jthread`, `QRunnable`, `QFuture`, and makes no FFTW call of its own
(no `fftw` in its code).

### 8. Undo
The mute is the original clip's own model change, so **one undo after a successful Apply unmutes the original clip**.
The new track, its clip and the written file stay (LMMS does not journal adding a track; removing them is the user's
business). No journal checkpoint of your own.

### 9. Test - `tests/src/core/RemoveNoiseWindowTest.cpp`
A QtTest widget test: class `RemoveNoiseWindowTest`, `QTEST_MAIN(RemoveNoiseWindowTest)`,
`#include "RemoveNoiseWindowTest.moc"`, `Engine::init(true)` / `Engine::destroy()` around the cases, real WAV fixtures in
a `QTemporaryDir`. It must contain these four slots with exactly these names, covering at least what their names say
(more slots are welcome):
* `the_item_is_disabled_for_a_clip_without_a_sample`
* `the_file_name_is_numbered_and_never_overwrites`
* `apply_adds_a_new_track_and_mutes_the_original`
* `errors_show_one_message_and_change_nothing`

### 10. What must stay green
Builds with **zero warnings**, every unit test passes (yours by name included), the bundled demo still renders.

## Acceptance criteria
1. `include/RemoveNoiseWindow.h` declares exactly the interface of rule 2 (guard `LMMS_REMOVE_NOISE_WINDOW_H`,
   `Q_OBJECT`, `LMMS_EXPORT`, `lmms::gui`, `DefaultAmountDb = 20`).
2. `constructContextMenu()` calls `RemoveNoiseWindow::addRemoveNoiseAction(cm, m_clip, this)` once, after the key item,
   header included; one item `Remove noise` per call, enabled exactly when `DetectTempoWindow::canDetectTempo(clip)`;
   adding it changes nothing; triggering it opens one visible window parented to `parent`.
3. The window: title `Remove noise`, `Qt::Window`, non-modal, layout top to bottom amount label / horizontal slider
   0..60 at 20 / message label (plain text, visible, empty) / `Apply`; the label reads `Amount: <n> dB` for the slider's
   value; `setAmountDb()` clamps to 0..60; closing hides and keeps the window.
4. `outputFileFor()` follows rule 6 exactly (project folder or, unsaved, the sample's folder; `completeBaseName`;
   `-denoised.wav`, then `-denoised-2.wav`, `-3`, ...; any existing entry skipped); nothing is ever overwritten.
5. Apply writes a stereo 32-bit float WAV at the sample's own rate whose audio is bit-identical to
   `reduceNoise()` of the clip's whole sample at `amountDb()`; it is done when `applyNoiseRemoval()` returns.
6. Apply appends one sample track named after the file, on the original's mixer channel, with exactly one clip at
   the original's position, length, start offset and auto-resize; the original is muted and otherwise unchanged; one
   undo unmutes it and leaves the new track.
7. Apply once per window; a second window is a second Apply (next numbered file).
8. Errors: `No noise removed: the sample is too short or cannot be cleaned.` (checked before writing, so it wins over
   a write failure), `Could not write the cleaned file: <path>`, `The clip has no sample any more.` - each exactly, each
   changing nothing, the window open and able to retry.
9. Only the seven files of rule 1 change; the listed files are byte-identical; one sorted line per CMake list; no
   worker thread, no modal dialog, no FFTW call in `src/gui/RemoveNoiseWindow.cpp` (comments do not count).
10. The test file has the four slots of rule 9; build warning-free, all unit tests, your test, the demo render green.
11. Similar samples window (section "Also" below): it starts at exactly 560 x 380; after a finished search the Name and
    Folder columns are at least as wide as the widest entry's text, so no name is cut.

## Also: Similar samples window sizing

A separate small fix found in the real-GUI run of WP-1062 ("Find similar samples", `src/gui/SimilarSamplesWindow.cpp`,
on `main`): names in the result list are cut (`hihat_open...`, `bassdrum0...`, so `bassdrum02` and `bassdrum03` cannot
be told apart), and the window opens very small (about 320 x 280). Change **only** `src/gui/SimilarSamplesWindow.cpp`,
by **adding** lines (no existing line changed or removed), and nothing else about that window's behaviour:
* **Default size.** In the constructor call `resize(560, 380);` so the window starts at exactly **560 x 380** pixels
  (width x height), before and after `show()`. No minimum or maximum size is set; the user may still resize it.
* **Columns fit their contents.** In `finish()`, after the result rows have been added to the tree (and only when there
  are rows), call `resizeColumnToContents(0)` and then `resizeColumnToContents(1)` on the `QTreeWidget`: column 0
  (Name) and column 1 (Folder) each become as wide as their widest entry (and header), so every listed name and folder
  is shown in full. Column 2 (Distance) is left as it is. No eliding mode, font or header change.
* The existing rows, texts, order, status line, double-click preview and cancel behaviour stay exactly as they are,
  and `include/SimilarSamplesWindow.h` stays byte-identical (the test hooks `rowCount()`, `rowText()`, `isBuilding()`
  already exist; the tree is reachable as the window's one `QTreeWidget` child).
* Acceptance, as the hidden check sees it: a window built with the existing constructor
  `SimilarSamplesWindow(sampleFile, rootFolder, cacheFile, {})` has `size() == QSize(560, 380)`; after its build has
  finished with names of 30 characters and more, for every row `columnWidth(0)` is at least
  `QFontMetrics(tree->font()).horizontalAdvance(<name>)` (and the same for column 1 with the folder text), i.e. no name
  is elided.

## Real-run bar

Gate needs-run: the planner runs the built commit before it merges (not the agent's job).
* Set: the 5 noisy files of `lmms-spike/realrun/noise/wp1051holdout2` (the `*.wav` without `.clean`), each at its own
  sample rate on a sample clip of a sample track, cleaned through the window's Apply at the default amount (20 dB).
* PASS when on 5 of 5: exactly one new sample track holding one clip at the original clip's position and length; the
  original clip muted and its sample unchanged; the written WAV exists at the path of rule 6, did not overwrite
  anything, and its audio matches `reduceNoise()` of the clip's sample within the stated format tolerance (32-bit float:
  bit-identical); and its 0.1-1.9 s noise-only stretch is at least 10 dB quieter than the original's.
* PLUS one click-through in the real LMMS GUI on a virtual display (`agent-build-kit/loop-lmms/e2e/gui.sh`):
  right-click the clip -> "Remove noise" -> Apply, and a screenshot shows the new track.

## Out of scope
* Any change to `reduceNoise()`, `DetectTempoWindow`, `SampleClip`/`Clip` or the stem window, including factoring a
  shared helper out of them.
* A worker thread, a progress bar, a preview/A-B button, a noise-profile picker, a frequency view, de-reverb.
* Writing only the part of the sample the clip plays; carrying the original's reverse flag, sample start/end frames or
  amplification over to the new clip; any other file format than 32-bit float WAV.
* Undoing the new track or deleting the written file; provenance records in `<aidata>`; saving the project.
* The item on any clip but a sample clip; a keyboard shortcut; applying to several clips at once.
* Anything else in the Similar samples window: its search, its columns' contents, saving the window size.

## Git
* Branch `wp-1052-remove-noise-clip` from `main`.
* One commit; message: `WP-1052: "Remove noise" on a sample clip - cleaned audio as a new clip on a new track, original muted`.
* Do not push or merge. Do not commit anything under a submodule path.

## Handoff report - completed by the agent

### What was done
- New `include/RemoveNoiseWindow.h`, `src/gui/RemoveNoiseWindow.cpp`, `tests/src/core/RemoveNoiseWindowTest.cpp`; one sorted line each in `src/gui/CMakeLists.txt` and `tests/CMakeLists.txt`; `SampleClipView::constructContextMenu()` gains the include, a separator and `RemoveNoiseWindow::addRemoveNoiseAction(cm, m_clip, this);` after the key item.
- Similar samples window: `resize(560, 380);` in the constructor, `resizeColumnToContents(0)` and `(1)` in `finish()` after the rows were added (only reached when there are rows).
- Decisions: the gate is `DetectTempoWindow::canDetectTempo()`; the output is written with libsndfile (stereo, `SF_FORMAT_WAV | SF_FORMAT_FLOAT`) into a `QFile` opened `WriteOnly | NewOnly`, a half-written file is removed; Apply runs `reduceNoise()` on the GUI thread; the original is muted with `setMuted(true)` (journalled by its own model). No error path changes anything.

### Evidence
- Build: `lz_build.sh <worktree> --test --out .../b1052` exit 0, `grep -ci warning` on the log: 0.
- `QT_QPA_PLATFORM=offscreen ctest` in `b1052/tests`: `100% tests passed, 0 tests failed out of 48`.
- `./RemoveNoiseWindowTest`: `Totals: 7 passed, 0 failed, 0 skipped` (the four required slots plus a deleted-clip slot).
- Criteria 1-10 covered by the code and the test slots above (menu item enabled state, window layout/range/clamp/hide, numbering incl. directory entries, bit-identical float WAV at the sample's rate, track name/mixer channel/position/length/offset/auto-resize, mute + one undo, once per window, three error messages with retry after the folder became writable). Criterion 11 (Similar samples sizing) implemented as specified; not covered by my own test (hidden check).
- Not done by me: the needs-run real-run and GUI click-through (planner's job).
