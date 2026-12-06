---
id: WP-1033
title: "Audio to MIDI" in a sample clip's context menu - the transcription job's small non-modal window
phase: B
status: ready
depends_on: [WP-1032, WP-1043, WP-1012, WP-1034]
estimate_agent_hours: 1
human_review: none
touches: [include/AudioToMidiProgressWindow.h, src/gui/AudioToMidiProgressWindow.cpp, src/gui/clips/SampleClipView.cpp, src/gui/CMakeLists.txt, tests/src/core/AudioToMidiProgressWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
This is the GUI half of the milestone "right-click an audio clip -> audio to MIDI -> an instrument track with the
notes appears". `ai::TranscribeJob` (WP-1032, on `main`) already does the whole job: it posts
`{"backend":"basicpitch","task":"transcribe",...}` to the sidecar, polls `GET /jobs/<id>`, reports
`progress(int percent)`, `failed(const QString&)` and `finished(int tracks)`, and when the job is done it reads the
MIDI file the sidecar wrote and puts the notes into the song **itself** (WP-1043) - one instrument track with one MIDI
clip, one mixer channel, both named after the audio file, the song tempo never touched. What is missing is the user's
half: reaching that job from a clip in the track editor, and seeing - while it runs - how far it has got, with a way
out. This package is that thin visible layer: one context-menu item and one small non-modal window. It contains **no**
job logic, no HTTP, no MIDI reading and no track building.

WP-1012 built exactly this shape for stem splits: `StemSplitProgressWindow` - the "Split stems" menu item and a
non-modal window with one percent line, one error line and a `Cancel` button. **Read that pair of files first; this
package is the same window for a different kind of job.** Reuse what is genuinely shared and cheap: the clip gate is
the existing public `StemSplitProgressWindow::canSplitStems(clip)`, called, not copied. Everything else is written
again inside your own new files.

Existing code to read before you write anything:
* `include/StemSplitProgressWindow.h` and `src/gui/StemSplitProgressWindow.cpp` - the window, the menu-item helper, the
  clip gate, the sidecar-port rule, the way a job is let go of.
* `include/TranscribeJob.h` - `TranscribeJob( int port, const QString& audioFile, QObject* parent = nullptr )`,
  `start()`, the three signals, `setPollInterval()` / `pollInterval()`, `setJobTimeout()` / `jobTimeout()`.
* `include/SampleClip.h` - `sampleFile()` (a clip stores the path *shortened* as `prefix:path`, so the sidecar only
  understands it after `PathUtil::toAbsolute()`) and `sampleLength()`.
* `src/gui/clips/SampleClipView.cpp` - `constructContextMenu()`, where the "Split stems" item is added.
* `tests/src/core/TranscribeJobTest.cpp` - the fake sidecar, the SMF fixtures and the `done` snapshot you need for a
  real end-to-end test; `tests/src/core/StemSplitProgressWindowTest.cpp` - the widget-test set-up.

## Spec - normative
Everything is in namespace `lmms::gui`, LMMS style (tabs, brace style of the surrounding files). No new dependency, no
new library, nothing under `plugins/` and nothing in a submodule.

### 1. Files and build lines
New: `include/AudioToMidiProgressWindow.h`, `src/gui/AudioToMidiProgressWindow.cpp`,
`tests/src/core/AudioToMidiProgressWindowTest.cpp`.
Modified: `src/gui/clips/SampleClipView.cpp`, `src/gui/CMakeLists.txt`, `tests/CMakeLists.txt`. Nothing else.

`src/gui/CMakeLists.txt` and `tests/CMakeLists.txt` each get **exactly one** new line, inside the existing list and in
the list's own sorted position: `gui/AudioToMidiProgressWindow.cpp` and `src/core/AudioToMidiProgressWindowTest.cpp`.
Never reformat or reorder those lists.

`include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`, `include/TranscribeJob.h`,
`src/core/TranscribeJob.cpp`, `include/SampleClip.h` and `src/core/SampleClip.cpp` stay **byte-identical** - that
includes not extracting a shared helper into them. The stem window's behaviour and interface must not change, and
"the same code, factored out" is a separate package. Keep the whole change under **300 changed source lines** (files
under `tests/` do not count).

### 2. The interface - exact
`include/AudioToMidiProgressWindow.h`: include guard `LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H`, `Q_OBJECT`, and in
namespace `lmms::gui`

```cpp
class LMMS_EXPORT AudioToMidiProgressWindow : public QWidget
{
    Q_OBJECT
public:
    AudioToMidiProgressWindow( ai::TranscribeJob* job, QWidget* parent = nullptr );
    QString percentText() const;
    QString errorText() const;
    bool hasJob() const;
    static void addAudioToMidiAction( QMenu* menu, SampleClip* clip, QWidget* parent );
    static AudioToMidiProgressWindow* startAudioToMidi( SampleClip* clip, QWidget* parent );
public slots:
    void updatePercent( int percent );
    void showFailure( const QString& error );
    void jobFinished( int tracks );
    void cancel();
protected:
    void closeEvent( QCloseEvent* event ) override;
private:
    ... yours ...
};
```

Those names, types and signatures are the interface - they are what the tests call. The private part is yours.
Forward-declare `QMenu`, `QLabel` and `QPushButton` **outside** `namespace lmms` (inside it they shadow the real Qt
classes), and `lmms::SampleClip` / `lmms::ai::TranscribeJob` inside. The constructor takes ownership of `job` - it
becomes a child of the window - and a null `job` is legal: the window then only ever shows an error.

`percentText()` is the text of the percent line as the user sees it, `errorText()` the text of the error line (empty
while nothing failed), and `hasJob()` is true from a constructor call with a job until this window lets go of it.

### 3. The menu item
`addAudioToMidiAction(menu, clip, parent)` adds **one** item whose text is exactly `Audio to MIDI` (through `tr()`) to
`menu`, and returns nothing. A null `menu` is simply left alone. The item is added for every clip, including one that
cannot be transcribed - it is there so that the user sees it exists, and it is disabled. Until the item is triggered,
adding it must do nothing at all: no `TranscribeJob`, no window, no request, no change to the clip.
`SampleClipView::constructContextMenu()` calls it exactly once, as
`AudioToMidiProgressWindow::addAudioToMidiAction(cm, m_clip, this);` - the view's own clip and the view as parent -
directly after the existing `StemSplitProgressWindow::addSplitStemsAction(cm, m_clip, this);` line, with the header
included. `parent` is what the window's `QWidget` parent becomes.

### 4. The gate - which clip can be transcribed
The item is enabled exactly when `StemSplitProgressWindow::canSplitStems(clip)` is true: a clip with a sample file
whose sample is not empty. Call that function; do not re-state the condition. So a clip with audio in a file is
enabled; a clip with no file, a clip whose sample lives only in memory, a clip whose file holds no audio and a null
clip are all disabled - and the two sidecar items of one clip are always enabled or disabled together.

### 5. Starting a transcription, in this order
`startAudioToMidi(clip, parent)`:
1. **The gate first.** If `StemSplitProgressWindow::canSplitStems(clip)` is false, return `nullptr` - no job, no
   window, no request, whatever the environment says.
2. `const QString audioFile = PathUtil::toAbsolute(clip->sampleFile());` - the sidecar only understands a real path,
   and a clip stores a shortened `prefix:path`.
3. **The sidecar port, read again on every call and never cached**: the value of `LMMS_AI_SIDECAR_PORT`, trimmed; it
   must parse as a whole number in `1..65535`. Anything else - unset, empty, only spaces, `abc`, `0`, `-1`, `65536`,
   `47111x`, `1.5` - means no job. This is the very rule of the "Split stems" item; a valid port of every usable form
   (`1`, `65535`, `"  40  "`) works.
4. With a port: `new ai::TranscribeJob(port, audioFile)` - the absolute path, not the clip's shortened one. The job
   keeps **its own** default poll interval (500 ms) and its own default timeout (300000 ms): do not call
   `setJobTimeout()` or `setPollInterval()` on it. A longer deadline for transcriptions, if one is ever needed, is a
   separate package.
5. `new AudioToMidiProgressWindow(job, parent)`. Without a port: no job, and the window shows the error line
   `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)` (through `tr()`, the exact same text the stem window uses).
6. `window->show();` - the window is on screen before the job is started, because a request keeps processing events.
7. If there is a job, `job->start();`. Return the window.

Nothing here spawns a sidecar, opens a socket, starts a thread or touches the network: `TranscribeJob` is the only
thing that talks to the sidecar, and the sidecar is only ever reached on `127.0.0.1`.

### 6. The window
Title `Audio to MIDI` (through `tr()`), `Qt::Window` window flags, non-modal - never `setWindowModality`, never
`exec()`, never `QMessageBox` - so the user keeps working while the sidecar runs. Its layout holds, in this order:
one percent `QLabel` whose text starts as `0%`, one error `QLabel`, and one `QPushButton` with the text `Cancel`
(through `tr()`). Both labels are shown from the start - the error label is visible while it is empty, so the layout
does not jump when something fails - and both use `Qt::PlainText`, because the text comes from the sidecar.
`startAudioToMidi()` returns with the window visible, parented to `parent`.

### 7. What the job reports lands where
* `progress(percent)` -> the **same** percent line, showing `<percent>%` - `updatePercent(40)` puts `40%` there, and
  no old percent is left on screen.
* `failed(error)` -> the error line, the message **unchanged** (`showFailure` shows exactly what it is given), and the
  window stays open and visible so that the user can read it. A failure does not make the window let go of the job.
* `finished(tracks)` -> `jobFinished(tracks)`.

### 8. When the job is done
`finished(tracks)` means the sidecar job is over and, when `tracks` is 1, the instrument track and its mixer channel
are already in the song - because `TranscribeJob` put them there, never this window (this window's files must not
call `addNoteTrack`, create an `InstrumentTrack` or touch `Engine::getSong()`). `jobFinished()` therefore:
* lets go of the job (rule 10), and
* hides the window (`hide()`, not `close()`, not `deleteLater()`).

A transcription changes **nothing** about the clip it was started for: `tracks == 1` or `tracks == 0`, the clip is
left exactly as it was - not muted (unlike a split, which mutes: do not copy that part), not renamed, not removed, its
`sampleFile()`, `length()` and `startPosition()` unchanged, and the song's track list and tempo are not the window's
business. A job that ends with no notes (`tracks == 0`, a MIDI file with no notes in it) adds no track - and hides the
window just the same.

### 9. Cancel and closing
The `Cancel` button is connected to `cancel()`; `closeEvent()` does the same as `cancel()` and then accepts the event.
Both let go of the job and hide the window. The window never destroys itself: after Cancel, after closing and after a
finished job it is hidden and still alive as a child of `parent` (only hidden - the same object can be shown again).

### 10. Letting go of the job - all four steps, in this order
Nothing else may destroy or silence the job, and this belongs to the window, not to the job:
1. `m_job->disconnect(this)` - so that nothing the job reports later, however it arrives, can reach this window;
2. `m_job->setPollInterval(std::numeric_limits<int>::max())` - so that no further status request is armed;
3. `m_job->deleteLater()`, never `delete m_job`; the window itself is never deleted, neither with `delete` nor with
   `deleteLater()`: a request may still be out inside the sidecar client, which is where a cancel lands too;
4. `m_job = nullptr`, so `hasJob()` is false from here on, and a second Cancel or a Cancel after a close touches
   nothing (the function does nothing when there is no job).
After that, a `progress`, `failed` or `finished` emitted late changes no line of the window, and a window already
hidden stays hidden.

### 11. Test - `tests/src/core/AudioToMidiProgressWindowTest.cpp`
A QtTest widget test: its own class, `QTEST_MAIN(AudioToMidiProgressWindowTest)` and
`#include "AudioToMidiProgressWindowTest.moc"`, `Engine::init(true)` / `Engine::destroy()` around the case, and real
WAV fixtures written into a `QTemporaryDir`. It must contain these four slots with exactly these names, covering at
least what their names say (more slots of your own are welcome, and a real end-to-end slot against a fake sidecar is
the best one):
* `the_item_is_enabled_only_for_a_clip_with_audio_in_a_file`
* `the_window_shows_percent_and_error_from_the_job`
* `cancel_gives_up_the_job_and_hides_the_window`
* `no_sidecar_port_shows_the_error_only`

### 12. What must stay green
Builds with **zero warnings** and every unit test passes, including your own test by name. The bundled demo still
renders. No other file's behaviour changes.

## Acceptance criteria
1. `include/AudioToMidiProgressWindow.h` declares exactly the interface of rule 2 (guard
   `LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H`, `Q_OBJECT`, `LMMS_EXPORT`, `lmms::gui`).
2. `SampleClipView::constructContextMenu()` calls `AudioToMidiProgressWindow::addAudioToMidiAction(cm, m_clip, this)`
   exactly once, right after the split item, header included.
3. One menu item per call, text exactly `Audio to MIDI`, present for every clip, enabled exactly when
   `StemSplitProgressWindow::canSplitStems(clip)` is true; adding it starts nothing.
4. `startAudioToMidi()` follows the order of rule 5: gate, absolute path, port read per call, job, window, `show()`,
   `start()`; it returns the visible window or `nullptr` for a clip that cannot be transcribed; the job keeps 500 ms
   polling and 300000 ms timeout.
5. The window is a visible non-modal `Qt::Window` titled `Audio to MIDI` with a percent line starting `0%`, a visible
   error line and a `Cancel` button, in that order from top to bottom; both labels use `Qt::PlainText`; the port
   error is exactly
   `no AI sidecar port set (LMMS_AI_SIDECAR_PORT)`; the port matrix of rule 3 behaves as stated.
6. `progress` updates the one percent line to `<percent>%`; `failed` shows the message unchanged and keeps the window
   visible with a job; a real `done` snapshot from a fake sidecar puts exactly one new instrument track (named after
   the audio file) and one mixer channel into the song, leaves the original clip byte-for-byte as it was - not muted -
   and leaves the tempo alone, while the window hides.
7. Cancel, closing and a finished job all let go of the job by the four steps of rule 10, hide the window, keep the
   window object alive, and a late signal afterwards reaches nothing. Cancel or close while a status request is out is
   safe, and a second one is harmless.
8. Two triggers on one clip give two independent windows, each with its own job and its own lifetime.
9. Only the six files of rule 1 change; the stem-window and `TranscribeJob` files are byte-identical; the two CMake
   lists get one sorted line each; under 300 changed source lines; no threading, no `QProcess`, no sidecar spawning,
   no second socket client. `src/gui/AudioToMidiProgressWindow.cpp` mentions none of these, not even in a call
   that does nothing: `QThread`, `QtConcurrent`, `std::thread`, `QProcess`, `QTcpSocket`, `QNetworkAccessManager`,
   `QLocalSocket`, `setWindowModality`, `exec(`, `QMessageBox`, `QDialog`, `addNoteTrack`, `InstrumentTrack`,
   `MixerChannel`, `SampleTrack`, `NoteTrack`, `PatternTrack`, `loadStemBundle`, `importMidi`, `setMuted`, `muted`,
   `setJobTimeout`, or `setPollInterval` with a number literal (comments do not count).
10. The test file has the four slots of rule 11; `std_gates` - build, warning-free, all unit tests, your test by name,
    the demo render - is green.

## Real-run bar

Gate needs-run: the planner runs the built commit with the real sidecar (opsidecar, Basic Pitch) before it merges
(not the agent's job).
* Set: the 5 smallest files of the 23 WTC preludes (the hold-out set, held back from every draft and fixture), each
  on a sample clip of a sample track and transcribed **through the menu action** (`Audio to MIDI`), one at a time,
  each file at its own sample rate - no file is converted or resampled first.
* Bar, on 5 of 5: the window reaches `finished(1)` and hides; exactly one new instrument track and one new mixer
  channel, both named after the audio file, the track holding at least 20 notes; the original clip byte-for-byte as
  it was and not muted; the tempo unchanged; no status request after `finished`.
* Cancel, on 1 more run of the first file: Cancel at the first `progress`; 30 s later no track or channel was added
  and no status request was sent after the one that was out when Cancel was pressed.

## Out of scope
* Any change to `StemSplitProgressWindow`, `TranscribeJob`, `SampleClip` or the sidecar client - including factoring a
  shared helper out of them.
* Muting, moving, renaming or removing the clip the transcription was started for; deleting it; a "replace the clip
  with the MIDI" behaviour.
* Changing the transcription job's poll interval or timeout, adding a progress bar, an ETA, a per-stage text or a
  cancel request to the sidecar (a cancellation request is `TranscribeJob`'s own business, not the window's).
* Starting a sidecar, choosing a port, a port picker, any network beyond the sidecar on `127.0.0.1`, and any other
  backend or task than `basicpitch` / `transcribe`.
* MIDI clips: no clip editor work, no note editing, no second track per clip, no batch over several clips, no
  "apply to all clips of a track".
* A menu item on anything but a sample clip (MIDI clips, pattern clips, automation clips), and any keyboard shortcut.
* Undo/redo of the added track, saving, provenance records, and the stem window's rules.

## Git
* Branch `wp-1033-audio-midi-sample-clip` from the current HEAD (the integration base: do not switch to main first).
* One commit; message: `WP-1033: "Audio to MIDI" in the sample clip menu - the transcription job's progress window`.
* Do not push or merge. Do not commit anything under a submodule path.

## Handoff report - completed by the agent

Branch `wp-1033-audio-midi-sample-clip` from the integration base (HEAD `80d3b91b7`), one commit. Nothing was
pushed or merged. Everything below was run by the agent in this worktree; `<B>` is
`/home/shubhankar_dgx/qwen-scratch/par/WP-1033-audio-midi-sample-clip/build/lzb.lzZgR7`, the build dir printed by
`bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test`.

### Files - exactly rule 1

```
$ git status --short            (before the commit)
 A include/AudioToMidiProgressWindow.h
 A src/gui/AudioToMidiProgressWindow.cpp
 M src/gui/CMakeLists.txt
 M src/gui/clips/SampleClipView.cpp
 M tests/CMakeLists.txt
?? TASKS/WP-1033-audio-midi-sample-clip.md
?? tests/src/core/AudioToMidiProgressWindowTest.cpp
```

`include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`, `include/TranscribeJob.h`,
`src/core/TranscribeJob.cpp`, `include/SampleClip.h` and `src/core/SampleClip.cpp` are byte-identical - the gate is
called, not copied, and no helper was extracted into them:

```
$ git diff --name-only HEAD -- include/StemSplitProgressWindow.h src/gui/StemSplitProgressWindow.cpp \
      include/TranscribeJob.h src/core/TranscribeJob.cpp include/SampleClip.h src/core/SampleClip.cpp | wc -l
0
```

The two CMake lists got one line each, in the list's own sorted position, nothing reordered:

```diff
--- a/src/gui/CMakeLists.txt
 	gui/AudioDeviceSetupWidget.cpp
+	gui/AudioToMidiProgressWindow.cpp
 	gui/AutomatableModelView.cpp
--- a/tests/CMakeLists.txt
 	src/core/AudioEngineTeardownTest.cpp
+	src/core/AudioToMidiProgressWindowTest.cpp
 	src/core/AutomatableModelTest.cpp
```

### 1. The interface (rule 2)

`include/AudioToMidiProgressWindow.h` - guard `LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H`, `Q_OBJECT`, `LMMS_EXPORT`,
`lmms::gui`, `QLabel`/`QMenu`/`QPushButton` forward-declared outside `namespace lmms`, `SampleClip` and
`ai::TranscribeJob` inside:

```
$ grep -n "LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H\|^class QLabel\|^class QMenu\|^class QPushButton\|class LMMS_EXPORT\|Q_OBJECT\|AudioToMidiProgressWindow( ai::\|static \|public slots\|closeEvent" include/AudioToMidiProgressWindow.h
22:#ifndef LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
23:#define LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
31:class QLabel;
32:class QMenu;
33:class QPushButton;
57:class LMMS_EXPORT AudioToMidiProgressWindow : public QWidget
59:	Q_OBJECT
64:	AudioToMidiProgressWindow( ai::TranscribeJob* job, QWidget* parent = nullptr );
72:	static void addAudioToMidiAction( QMenu* menu, SampleClip* clip, QWidget* parent );
75:	static AudioToMidiProgressWindow* startAudioToMidi( SampleClip* clip,
78:public slots:
85:	void closeEvent( QCloseEvent* event ) override;
101:#endif // LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
$ grep -n "percentText() const;\|errorText() const;\|hasJob() const;\|void updatePercent\|void showFailure\|void jobFinished\|void cancel();" include/AudioToMidiProgressWindow.h
66:	QString percentText() const; // the one percent line, as the user sees it
67:	QString errorText() const; // the error line, empty until something failed
68:	bool hasJob() const; // until Cancel, closing or a finished job
79:	void updatePercent( int percent );
80:	void showFailure( const QString& error );
81:	void jobFinished( int tracks ); //! the job is over, its track in the song
82:	void cancel();
```

### 2. The view calls it exactly once, right after the split item

```diff
--- a/src/gui/clips/SampleClipView.cpp
+++ b/src/gui/clips/SampleClipView.cpp
@@ -31,6 +31,7 @@
+#include "AudioToMidiProgressWindow.h"
 #include "FileDialog.h"
@@ -174,6 +175,7 @@ void SampleClipView::constructContextMenu(QMenu* cm)
 	StemSplitProgressWindow::addSplitStemsAction(cm, m_clip, this);
+	AudioToMidiProgressWindow::addAudioToMidiAction(cm, m_clip, this);
```

```
$ grep -c "addAudioToMidiAction" src/gui/clips/SampleClipView.cpp
1
```

### 3.-4. One item per call, `Audio to MIDI`, enabled exactly when `canSplitStems()` is

Covered by `the_item_is_enabled_only_for_a_clip_with_audio_in_a_file`: a clip with audio in a file is enabled; an
empty clip, a memory-only clip, a clip whose file holds 8 frames (`sampleLength() == 0`) and a null clip are
disabled; the item exists for all five cases with text exactly `Audio to MIDI`; `addAudioToMidiAction(nullptr, ...)`
leaves a null menu alone; the enabled state is asserted against
`StemSplitProgressWindow::canSplitStems(clip)` for the same clip, so the two sidecar items of one clip always move
together; and after all of that the song holds exactly the four clips the slot itself created - the mixer channel
count is unchanged, no clip is muted, and one call adds exactly one item:

```
QDEBUG : ...the_item_is_enabled_only_for_a_clip_with_audio_in_a_file() the item is there for all 5 cases and enabled for exactly 1 of them
```

```
$ QT_QPA_PLATFORM=offscreen <B>/tests/AudioToMidiProgressWindowTest
PASS   : AudioToMidiProgressWindowTest::the_item_is_enabled_only_for_a_clip_with_audio_in_a_file()
```

### 5.-6. `startAudioToMidi()` order, the port matrix and the window

`the_window_shows_percent_and_error_from_the_job` checks the visible non-modal `Qt::Window` titled `Audio to MIDI`,
parented to the caller, percent line `0%` first, error line second (both visible from the start, both
`Qt::PlainText`), `Cancel` third - the order is read out of the window's own `QVBoxLayout`, not from geometry -
then `progress(40)` -> `40%`, `progress(100)` -> `100%` (no old percent left), `failed(...)` -> the message
unchanged with the window still visible and `hasJob()` still true, `finished(1)` -> hidden, no job, window alive.

`no_sidecar_port_shows_the_error_only` runs the whole matrix of rule 3, then the positive ports, and proves that the
started job keeps its own defaults and that a clip that cannot be transcribed gets nothing with a port and without
one:

```
QDEBUG : ...no_sidecar_port_shows_the_error_only() no port "47111x": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...no_sidecar_port_shows_the_error_only() no port "1.5": visible window, percent "0%", error "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)", job: none
QDEBUG : ...no_sidecar_port_shows_the_error_only() port "1" is a port: the window opened with a job (pollInterval() 500, jobTimeout() 300000) and no error
QDEBUG : ...no_sidecar_port_shows_the_error_only() port "65535" is a port: the window opened with a job (pollInterval() 500, jobTimeout() 300000) and no error
QDEBUG : ...no_sidecar_port_shows_the_error_only() port "  40  " is a port: the window opened with a job (pollInterval() 500, jobTimeout() 300000) and no error
QDEBUG : ...no_sidecar_port_shows_the_error_only() two triggers gave 2 windows and 2 jobs; 0 request(s) reached the fake sidecar
```

`"", "   ", "abc", "0", "-1", "65536", "47111x", "1.5"` and unset all give the error only; `1`, `65535`, `"  40  "`
give a job. Neither `setJobTimeout()` nor a literal `setPollInterval()` appears in the .cpp (see rule 9 check
below), so the job keeps 500 ms / 300000 ms - asserted above off the started job itself. The two-triggers part of
the same slot covers criterion 8: two windows, two different `TranscribeJob` children, giving one window's job up
leaves the other window visible with its job, and both jobs go away only through deferred deletion.

`the_menu_item_starts_the_job_of_the_clip_it_belongs_to` triggers the menu action itself and reads the submit body
the fake sidecar recorded, which names the clip's **absolute** path:

```
QDEBUG : ...the_menu_item_starts_the_job_of_the_clip_it_belongs_to() the item triggered a job for "/tmp/AudioToMidiProgressWindowTest-BASZfw/the take.wav" (2 requests)
```

### 7.-8. A real `done` snapshot, and what the clip is left as

`a_real_done_snapshot_adds_one_track_and_hides_the_window` runs the whole path against a fake sidecar (submit
`202 {"job_id":"j7"}`, then the sidecar-shaped `done` snapshot naming a hand-written 3-note `.mid`), with the clip
on a sample track and the song's tempo set to 144 beforehand:

```
QDEBUG : ...a_real_done_snapshot_adds_one_track_and_hides_the_window() the done snapshot over /tmp/AudioToMidiProgressWindowTest-CvRKaf/sidecar_output.mid added 1 track ("take 03") and 1 channel, left the clip as it was and the tempo at 144 BPM, and the window hid after 2 requests
PASS   : AudioToMidiProgressWindowTest::a_real_done_snapshot_adds_one_track_and_hides_the_window()
```

The slot asserts: the window hidden and `hasJob()` false, exactly one new `Track::Type::Instrument` appended after
every track that was there, named `take 03` - after the audio file, not after `sidecar_output.mid` - holding one
clip with a real tripleoscillator, the mixer channel count up by exactly one with that same name routed to the new
track, every track that was already there keeping its identity, `song->getTempo()` still 144, and the transcribed clip equal to a `ClipState` snapshot
taken before the job (name, position, length, sample file, track, solo, mute) with `isMuted() == false` - a split
mutes, a transcription does not. `2 requests` and a further 600 ms of event processing show no status request after
`finished`.

`a_job_that_adds_nothing_still_hides_the_window` adds a `done` snapshot whose MIDI file holds no note: 0 tracks, 0
new channels, window hidden, clip untouched; and a sidecar `failed` snapshot, whose message reaches the error line
as the job emits it:

```
QDEBUG : ...a_job_that_adds_nothing_still_hides_the_window() a job with no notes hid the window and added nothing; a failed job showed "job j7 failed: backend basicpitch is not installed" and stayed open
```

### 9.-10. Cancel, closing, letting go of the job, late signals

`cancel_gives_up_the_job_and_hides_the_window` clicks the button: hidden at once, `hasJob()` false, the job still
alive (`QPointer` - the click must not delete it), `pollInterval()` at `std::numeric_limits<int>::max()`, and a
`progress`, `failed` and `finished` emitted afterwards change neither line nor visibility. A second `cancel()` does
nothing; the window is only hidden and can be shown again; only `sendPostedEvents(nullptr, QEvent::DeferredDelete)`
destroys the job, and the window survives it. The same for `close()`, plus a second `close()` and a `cancel()`
afterwards. Then the case the rule is really about - Cancel while a status request is out: the fake sidecar answers
the submit and **never** answers the first status request, so the request is open when Cancel is pressed:

```
QDEBUG : ...cancel_gives_up_the_job_and_hides_the_window() Cancel with 2 request(s) out: no job left, 2 requests in total, window alive and hidden
PASS   : AudioToMidiProgressWindowTest::cancel_gives_up_the_job_and_hides_the_window()
```

After that Cancel, 800 ms of event processing produces no third request, no new track and a still-alive job on its
way to deferred deletion.

### 9. Only the six files, under 300 changed source lines, no threading/network

```
$ git diff --numstat HEAD -- include src
101	0	include/AudioToMidiProgressWindow.h
187	0	src/gui/AudioToMidiProgressWindow.cpp
1	0	src/gui/CMakeLists.txt
2	0	src/gui/clips/SampleClipView.cpp
changed source lines: 291
```

The token list of rule 9 in `src/gui/AudioToMidiProgressWindow.cpp` - the only hit of any of them is the
`setPollInterval(std::numeric_limits<int>::max())` of rule 10, never a number literal:

```
$ for t in QThread QtConcurrent std::thread QProcess QTcpSocket QNetworkAccessManager QLocalSocket \
      setWindowModality 'exec(' QMessageBox QDialog addNoteTrack InstrumentTrack MixerChannel SampleTrack \
      NoteTrack PatternTrack loadStemBundle importMidi setMuted muted setJobTimeout; do
      n=$(grep -cF -- "$t" src/gui/AudioToMidiProgressWindow.cpp); [ "$n" -gt 0 ] && echo "HIT $t $n"; done
$ grep -nF setPollInterval src/gui/AudioToMidiProgressWindow.cpp
182:	m_job->setPollInterval(std::numeric_limits<int>::max());
```

No thread, no `QProcess`, no socket in the new code: the window only constructs an `ai::TranscribeJob` and calls
`start()` on it.

### 10. Gates

```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/lzb.lzZgR7"
/home/shubhankar_dgx/qwen-scratch/par/WP-1033-audio-midi-sample-clip/build/lzb.lzZgR7
$ echo $?
0
$ grep -c "warning:" "$PWD/build/lzb.lzZgR7/lz_build.log"
0
$ grep -c "error:" "$PWD/build/lzb.lzZgR7/lz_build.log"
0
```

`ctest` inside that run:

```
      Start  8: AudioToMidiProgressWindowTest
37/40 Test  #8: AudioToMidiProgressWindowTest ....   Passed   15.99 sec
40/40 Test #39: TranscribeJobTest ................   Passed   17.83 sec
100% tests passed, 0 tests failed out of 40
```

The new test by name, run straight off the built binary (`QT_QPA_PLATFORM=offscreen`):

```
$ <B>/tests/AudioToMidiProgressWindowTest
PASS   : AudioToMidiProgressWindowTest::initTestCase()
PASS   : AudioToMidiProgressWindowTest::the_item_is_enabled_only_for_a_clip_with_audio_in_a_file()
PASS   : AudioToMidiProgressWindowTest::the_window_shows_percent_and_error_from_the_job()
PASS   : AudioToMidiProgressWindowTest::cancel_gives_up_the_job_and_hides_the_window()
PASS   : AudioToMidiProgressWindowTest::no_sidecar_port_shows_the_error_only()
PASS   : AudioToMidiProgressWindowTest::a_real_done_snapshot_adds_one_track_and_hides_the_window()
PASS   : AudioToMidiProgressWindowTest::a_job_that_adds_nothing_still_hides_the_window()
PASS   : AudioToMidiProgressWindowTest::the_menu_item_starts_the_job_of_the_clip_it_belongs_to()
PASS   : AudioToMidiProgressWindowTest::cleanupTestCase()
Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 15643ms
```

The four slots rule 11 asks for are the 2nd to 5th lines above, named exactly as required; the last three are my own
additions (end to end against the fake sidecar, the two jobs of one clip, the menu path).

The bundled demo still renders, twice:

```
$ for i in 1 2; do $B/lmms render data/projects/demos/Ashore.mmpz -f wav -o <workspace>/.logs/render_1033/out$i.wav; \
      echo "run $i: exit=$?"; done
run 1: exit=0
run 2: exit=0
-rw-rw-r-- 1 ... 22377560 ... out1.wav
-rw-rw-r-- 1 ... 22377560 ... out2.wav
```

### Notes for the reviewer

* `TranscribeJob::running()` stays true after the window lets go of a job - the window deliberately never stops the
  job (rule 10 only disconnects, stops the polling and defers the deletion). My first draft of the two-triggers slot
  asserted the opposite and was wrong about the window, not about the job; the test now asserts the lifetime
  (`QPointer` + deferred deletion) instead.
* A sidecar `failed` snapshot reaches the error line as `job <id> failed: <the sidecar's message>` - that prefix is
  `TranscribeJob`'s own wording (and `error` has to be an object with a `message` for the sidecar text to appear at
  all). The window still shows exactly what it is given; the test fixture was corrected to that shape.
* To stay inside the 300-changed-source-line bar of rule 9, the new .cpp carries noticeably fewer explanatory
  comments than its `StemSplitProgressWindow` counterpart, and the sidecar-port lookup is written inline in
  `startAudioToMidi()` instead of as a separate helper. Behaviour and the port matrix are identical; only the
  comment volume and the shape of that lookup differ.
* `PROPOSE:` `include/...h` + `src/gui/...cpp` for a progress window, a port lookup, a clip gate and a "let go of
  the job" block now exist twice (`StemSplitProgressWindow`, `AudioToMidiProgressWindow`) and are byte-comparable
  apart from the mute and the job timeout. Out of scope here; worth one small package of its own.
* The `Real-run bar` section (real sidecar, opsidecar/Basic Pitch, the 5 smallest WTC preludes through the menu
  action, and the Cancel-at-first-`progress` run) is the planner's, not the agent's - this package was never run
  against a real sidecar, only against the fake one in the test.
