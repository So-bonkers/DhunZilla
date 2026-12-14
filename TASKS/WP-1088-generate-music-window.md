---
id: WP-1088
title: "Generate music... - the Edit menu's window that asks the local ACE Music service for one song and adds it as a new sample track (plus timesignature in the request, the python setting and one shared watcher start)"
phase: E
status: ready
depends_on: [WP-1086]
estimate_agent_hours: 3
human_review: none
touches: [include/GenerateMusicWindow.h, src/gui/GenerateMusicWindow.cpp, include/AceMusicClient.h, src/core/AceMusicClient.cpp, include/AceMusicService.h, src/core/AceMusicService.cpp, src/core/main.cpp, src/gui/MainWindow.cpp, src/gui/CMakeLists.txt, tests/src/core/GenerateMusicWindowTest.cpp, tests/src/core/AceMusicClientTest.cpp, tests/src/core/AceMusicServiceTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

WP-1086 built the headless half of song generation with **ACE Music V1 Flash**: `AceMusicClient` (one song from
the local service, non-blocking, writes its WAV), `AceMusicService` (reuse a running service or start the program,
memory refusal, `watch()` idle stop) and `lmms ace-generate` / `lmms ace-watch`. This package is the GUI: an Edit
menu item "Generate music..." opens a non-modal window where the user describes the music, and one press of
Generate puts the song into the project as a new sample track, undoable in one step. Three small changes to the
WP-1086 classes come with it (§2).

**Your base is NOT `main`:** it is commit `250f6132b` (branch `wp-1086-ace-music-client-service`, the implemented
WP-1086, which merges before this package) - or a commit on top of it that the planner names. Read first,
completely: `TASKS/WP-1086-ace-music-client-service.md` on that commit, `include/AceMusicClient.h`,
`src/core/AceMusicClient.cpp`, `include/AceMusicService.h`, `src/core/AceMusicService.cpp`, the `ace-generate`
block of `src/core/main.cpp`, and the fake services in `tests/src/core/AceMusicClientTest.cpp` /
`AceMusicServiceTest.cpp` (copy what your test needs). Every failure text below comes from those classes - reuse
them, never re-word them.

Also read: `src/gui/RemoveNoiseWindow.cpp` (a DhunZilla window that adds a sample track: `Track::create(
Track::Type::Sample, Engine::getSong())`, `createClip`, `setSampleFile`), `src/gui/SidecarProgressWindow.cpp`
(`setWindowFlags(Qt::Window)`, `show()` then `raise()`), `src/gui/MainWindow.cpp` (the Edit menu, ~line 326) and
`tests/src/core/RemoveNoiseWindowTest.cpp` (`Engine::init(true)` / `Engine::destroy()` in a widget test).

### Verified facts (measured on the base; do not re-derive)
- **Adding a track is not journalled by LMMS** (no checkpoint in `Track::create` / `TrackContainer::addTrack`; the
  stem tracks of "Split stems" are not undoable either). `Engine::getSong()->addJournalCheckPoint()` saves the
  song's whole track list (`Song` is a `TrackContainer`; its `saveSettings` writes every track), and one
  `Engine::projectJournal()->undo()` restores it (`TrackContainer::loadSettings` under `journaldata` clears all
  tracks and re-creates them). Measured: checkpoint, then add a sample track with one clip -> one `undo()` leaves
  exactly the earlier tracks with their clips; the step before (a tempo change) is still undoable after it.
  The mixer is NOT part of that state - that is why the new track gets **no mixer channel of its own** (an own
  channel would stay behind after Undo).
- `Song::setProjectFileName` is private; `Engine::getSong()->projectFileName()` is empty for an unsaved project.
- LMMS's tempo range is `MinTempo` 10 .. `MaxTempo` 999 (`include/Song.h`); the time signature numerator is
  `Engine::getSong()->getTimeSigModel().getNumerator()`, range 1..32.
- There is no "AI folder" in this fork: the stem split's files live in the sidecar's own folder. This window
  uses the project's folder (as "Remove noise" does), or ACE Music's own song folder for an unsaved project (§5).
- ACE Music's request key `timesignature` is **the beats per bar** (its `docs/API.md`: "`bpm`, `keyscale`,
  `timesignature` | number, text, number | Replace the plan's tempo, key and beats per bar").
- On this aarch64 machine `acemusic serve` refuses to start unless `ACEMUSIC_PYTHON` names its Python environment;
  it writes "Automatic setup supports Apple silicon and Windows/Linux x64 with NVIDIA GPUs..." to its output and
  exits. WP-1086 already turns that into `ACE Music did not start: the service exited` plus its `lastOutput()`.
- Widget tests run offscreen (`QT_QPA_PLATFORM=offscreen`) with `QTEST_MAIN`.

## Spec - normative (this task file is the contract)

LMMS style (tabs, braces as in the surrounding files). No new dependency, no thread, no `QProcess` of the
window's own, nothing modal: the strings `setWindowModality`, `->exec(`, `.exec(`, `QMessageBox`, `QDialog`,
`QThread`, `QtConcurrent`, `std::thread`, `QEventLoop`, `processEvents`, `waitFor`, `QProcess` and `ace-watch`
must not appear in the code of `src/gui/GenerateMusicWindow.cpp` (comments do not count), nor
`setWindowModality`, `QMessageBox`, `QDialog`, `QThread` in its header. Never start the real ACE Music
program, never generate a real song (it needs ~10 GB of GPU memory the loop uses).

### 1. Files (these 13, plus the task file; stage no others)
- New: `include/GenerateMusicWindow.h` (include guard `LMMS_GUI_GENERATE_MUSIC_WINDOW_H`, GPL header naming the
  file), `src/gui/GenerateMusicWindow.cpp`, `tests/src/core/GenerateMusicWindowTest.cpp`.
- Changed: `include/AceMusicClient.h`, `src/core/AceMusicClient.cpp`, `include/AceMusicService.h`,
  `src/core/AceMusicService.cpp`, `src/core/main.cpp`, `src/gui/MainWindow.cpp`,
  `tests/src/core/AceMusicClientTest.cpp`, `tests/src/core/AceMusicServiceTest.cpp`.
- `src/gui/CMakeLists.txt`: one added line `	gui/GenerateMusicWindow.cpp`; `tests/CMakeLists.txt`: one added line
  `	src/core/GenerateMusicWindowTest.cpp` - each exactly once, at its sorted place in its list.
- These files only **gain** lines (nothing in them deleted or changed): both CMake files,
  `src/gui/MainWindow.cpp`, `include/AceMusicClient.h`, `src/core/AceMusicClient.cpp`, `include/AceMusicService.h`,
  `tests/src/core/AceMusicClientTest.cpp`, `tests/src/core/AceMusicServiceTest.cpp`.
Size for planning: the reference is about 520 changed source lines (window ~350, header ~110, the rest ~60).

### 2. Changes to the WP-1086 classes
**a) `AceMusicRequest`** gets, after `keyscale`, the field `int timesignature = 0;` (beats per bar). In the
`POST /api/sessions` body the key `timesignature` (an integer) is sent **only when `timesignature > 0`** (so
0 and negative values send no key; 1 is sent). Every other body rule of WP-1086 stays exactly as it is.

**b) `AceMusicSettings`** gets the field `QString python;` (default empty). `fromEnvironment()` fills it like
`program`: the environment variable `DZ_ACEMUSIC_PYTHON` when set and not empty, else
`ConfigManager::inst()->value("acemusic", "python")` when not empty, else empty. When the service starts its
program (WP-1086 step 5) and `python` is **not empty**, the program's environment gets
`ACEMUSIC_PYTHON=<python>` (in addition to `ACEMUSIC_LOW_VRAM` and `ACEMUSIC_DECODER_HALF`). When it is empty
nothing is added: an `ACEMUSIC_PYTHON` already in lmms's own environment passes through unchanged, and none is
set when lmms has none. The value is not checked (a wrong path ends in the service's own failure text).

**c) One watcher start, shared.** `AceMusicService` gets the public method
```cpp
bool startWatcher(const QString& lmmsProgram) const;
```
While `isOwned()`: starts `lmmsProgram` **detached** (`QProcess::startDetached()`) with arguments exactly
`ace-watch <settings port> <servicePid()>` and standard input, output and error all `QProcess::nullDevice()`;
returns whether it started. Not owned: starts nothing and returns `false`. This is the code `ace-generate` has
in `main.cpp` today: move it there. In `src/core/main.cpp` the `ready()` handler of `ace-generate` replaces its
own `QProcess watcher` block by `service.startWatcher( QCoreApplication::applicationFilePath() );` (it may be
called unconditionally: it starts nothing when the service is not ours) and the now unused
`#include <QProcess>` is removed - `QProcess` no longer appears in `main.cpp`. Behaviour of `ace-generate` and
`ace-watch` is unchanged.

### 3. The window - interface (exact)
```cpp
// forward declarations of Qt classes OUTSIDE namespace lmms (QAction, QCheckBox, QDateTime, QLabel, QLineEdit,
// QMenu, QPlainTextEdit, QProgressBar, QPushButton, QSpinBox, ...)
namespace lmms::gui
{
class LMMS_EXPORT GenerateMusicWindow : public QWidget
{
	Q_OBJECT
public:
	explicit GenerateMusicWindow(const AceMusicSettings& settings, QWidget* parent = nullptr);
	void setWatcherProgram(const QString& program);
	bool isRunning() const;
	AceMusicRequest request() const;
	static QString outputFolder(const QString& projectFile, const AceMusicSettings& settings);
	static QString outputFileFor(const QString& folder, const QDateTime& time);
	static QString trackNameFor(const QString& description);
	static QAction* addGenerateMusicAction(QMenu* menu, QWidget* parent);
	static GenerateMusicWindow* openGenerateMusic(QWidget* parent);
public slots:
	void generate();
	void cancel();
};
}
```
Private members, a `closeEvent` override and helpers are yours. The header includes `AceMusicClient.h` and
`AceMusicService.h`.
- The constructor keeps `settings`, sets `setWindowFlags(Qt::Window)` and the title `tr("Generate music")`, builds
  the widgets of §4 prefilled from `Engine::getSong()`, and does **not** show the window.
- `setWatcherProgram(program)`: the program `startWatcher()` is given (§6); default
  `QCoreApplication::applicationFilePath()` (lmms itself). Tests point it at a script.
- `isRunning()`: true from an accepted Generate until that take ended (success, failure or Cancel).
- `request()`: the song the fields describe **now** (§5).

### 4. What the window looks like
Every widget has the `objectName` given here (tests find them with `findChild`); texts exactly as written:
- A `QFormLayout` with these rows, top to bottom, label text first:
  - `Description`: `QPlainTextEdit` "description", placeholder `What the music should be like (required)`, empty.
  - `Lyrics`: `QPlainTextEdit` "lyrics", placeholder `Empty: instrumental, no vocals`, empty.
  - `Length`: `QSpinBox` "length", range 10..600, value 60, suffix `" s"` (space, s).
  - `Tempo`: a `QHBoxLayout` holding the `QSpinBox` "tempo" (range 10..999, value = `Engine::getSong()->getTempo()`,
    **disabled**) and the `QCheckBox` "useProjectTempo" with text `Use project tempo`, **checked**.
  - `Beats per bar`: `QSpinBox` "beatsPerBar", range 1..32, value = the song's time signature numerator.
  - `Key`: `QLineEdit` "key", empty, placeholder `Empty: the model decides`.
  - `Seed`: `QSpinBox` "seed", range -1..2147483647, value -1, special value text `Random` (-1 = random).
- Then a `QProgressBar` "progress" (range 0..100, value 0), a `QLabel` "stage" (plain text, empty), a `QLabel`
  "error" (plain text, word wrap, empty), a row of two `QPushButton`s "generate" (`Generate`) and "cancel"
  (`Cancel`), and last the **credit line**: a `QLabel` "credit" with rich text exactly
  `Music generation by <a href="https://acemusic.ai">ACE Music</a>` and `setOpenExternalLinks(true)` (its plain
  text is `Music generation by ACE Music`). The credit line is required by the ACE Music v1 Flash Community
  License for a product used by others: it is always there and never changes or hides while the window is shown.
- **Buttons:** Generate is enabled exactly when no take is running and `description` text `.trimmed()` is not
  empty (updated on every text change); Cancel is enabled exactly while a take is running.
- **Use project tempo:** unchecking it enables the tempo box; checking it disables the box and sets it to the
  song's current tempo.

### 5. The request, the file and the track name
`request()` returns an `AceMusicRequest` with:
- `caption` = the description `.trimmed()` (inner newlines and blanks kept);
- `lyrics` = the lyrics text exactly as typed (empty = instrumental);
- `duration` = the length box; `seed` = the seed box (-1 means not sent, by the client's rule);
- `bpm` = the song's current `getTempo()` while "Use project tempo" is checked, else the tempo box's value -
  but only when that number is within **30..300** (both accepted); outside it `bpm` = 0 (not sent);
- `timesignature` = the beats-per-bar box; `keyscale` = the key text `.trimmed()` (empty = not sent).

`outputFolder(projectFile, settings)`: `settings.out` when `projectFile` is empty, else
`QFileInfo(projectFile).absolutePath()` (e.g. `/music/projects/song.mmpz` -> `/music/projects`; a relative
`demo/x.mmp` -> the absolute path of `demo`).

`outputFileFor(folder, time)`: `<folder>/ace-<time as yyyyMMdd-HHmmss>.wav` (e.g. 2 Jan 2026 03:04:05 ->
`ace-20260102-030405.wav`). When something (file, folder or link) is already at that path, the next free of
`ace-<stamp>-2.wav`, `-3`, `-4`, ... is taken. Nothing is created.

`trackNameFor(description)` = `description.simplified().left(40).trimmed()` - blanks and newlines collapsed,
the first 40 characters, no blank at the end. Example: `"  Slow   dusty boom-bap beat, mellow Rhodes\n\tand soft
vinyl hiss  "` -> `Slow dusty boom-bap beat, mellow Rhodes` (39 characters: the 40th was a blank).

### 6. Generate, step by step
`generate()` - the Generate button and a programmatic call are the same:
1. A take is running, or the description `.trimmed()` is empty: nothing at all happens (no request, no change).
2. If "Use project tempo" is checked, the tempo box is set to the song's tempo. The take's request is
   `request()`, its track name `trackNameFor(<description text>)`, its file
   `outputFileFor(outputFolder(Engine::getSong()->projectFileName(), settings), QDateTime::currentDateTime())`;
   the folder is created (with parents) if missing. All three are fixed now for this take.
3. The take is running: the error line is cleared, the stage line shows `Starting ACE Music...`, the bar 0,
   Generate disabled, Cancel enabled - all before `generate()` returns.
4. A **new** `AceMusicService(settings, this)` for this take, then its `ensureRunning()`.
   - Its `ready()`: first `startWatcher(<watcher program>)` on it (it starts the `ace-watch` idle watcher exactly
     as `ace-generate` does, and only when the service is ours), then the service object is let go
     (`deleteLater()`). This happens also when the take was cancelled meanwhile - so a service the window
     started is always watched - but a cancelled take goes no further. Otherwise: the stage line shows
     `Planning`, and the window's one `AceMusicClient` (a child, kept for the window's life) gets
     `setBaseUrl(settings.baseUrl())` and `generate(<request>, <file>)`.
   - Its `failed(message)`: the take fails (§8) with `message`; when `message` starts with
     `ACE Music did not start: ` each line of that service's `lastOutput()` is added on its own line prefixed
     with two blanks (`message + "\n  " + line` for each line, oldest first) - that is how the service's own
     words (e.g. the missing `ACEMUSIC_PYTHON` text) reach the user. Every other text is shown alone.
     The service object is let go (`deleteLater()`).
5. Client `progress(stage, fraction)`: the bar shows `qRound(fraction * 100)`; the stage line shows `Planning`
   for every stage other than `music`; for `music` it shows `Writing music`, or `Decoding` once the fraction is
   **at or above 0.99** (the music tokens are written, the decoder renders the audio). Example with a 60 s song:
   750 tokens -> `Writing music`, bar 50; 1484 -> `Writing music`, 99; 1499 -> `Decoding`, 100.
6. Client `finished(path)` - **success**:
   - `Engine::getSong()->addJournalCheckPoint()`, then ONE new sample track
     (`Track::create(Track::Type::Sample, Engine::getSong())`, appended after all tracks) named the take's track
     name, holding ONE `SampleClip` at `TimePos(0)` (bar 1) loaded with `setSampleFile(path)`; no mixer channel
     of its own (the default one) and nothing else changed. So **one** `Engine::projectJournal()->undo()` removes
     exactly that track and leaves every earlier track and clip as it was. Nothing else is journalled by the take.
   - The stage line shows `Done`, the bar 100, the error line stays empty, Generate is enabled again, Cancel
     disabled. The window stays open (not hidden) for another take; a second take adds a second track and a
     second file.
7. Client `failed(message)` - the take fails (§8) with `message` exactly.

### 7. Cancel and close
`cancel()` (the Cancel button) when no take runs does nothing at all. During a take: the take ends at once -
`isRunning()` false, the error line shows `Cancelled`, the stage line empty, the bar 0, Generate enabled, Cancel
disabled; if the client is busy it is `cancel()`ed (which posts the song's `/stop`). Nothing of that take is
added afterwards - no track, no file, no further request of the song (the client's own late `failed("Cancelled")`
and a late `ready()`/`failed()` of the take's service change nothing on screen; the `ready()` still starts the
watcher, §6.4). A new Generate after Cancel is a fresh take (error line cleared first).
**Closing** the window (its `closeEvent`) is Cancel, then the window hides (it is not deleted).

### 8. Failures
A failure ends the take: the error line shows the text **verbatim** (the WP-1086 texts, e.g.
`ACE Music program not set`, `ACE Music program not found: <program>`, `ACE Music models not set`,
`ACE Music models not found: <models>`, `Not enough free memory for ACE Music (7.9 GiB free, 8 GiB needed)`,
`Invalid ACE Music port: 70000`, `Port <port> is used by another program`, `ACE Music is still loading its
models`, `ACE Music failed: <error>`, `ACE Music failed: HTTP 500`, `ACE Music failed: invalid reply`,
`Song failed: <message>`, and `ACE Music did not start: the service exited` with its output lines as in §6.4);
the stage line is empty, the bar 0, Generate enabled, Cancel disabled, the window stays open, **nothing is
added** to the song and no file is left by the window. The next take clears the error line.

### 9. The menu item
`addGenerateMusicAction(menu, parent)`: a null `menu` is left alone and `nullptr` returned. Otherwise exactly one
item `tr("Generate music...")` is added (always enabled) and returned; adding it opens nothing. Triggering it
calls `openGenerateMusic(parent)`.
`openGenerateMusic(parent)`: if `parent` has a **direct child** `GenerateMusicWindow`, that one is shown and
raised and returned (also when it was hidden); otherwise a new
`GenerateMusicWindow(AceMusicSettings::fromEnvironment(), parent)` is built, shown, raised and returned. With a
null `parent` every call builds a new window.
In `src/gui/MainWindow.cpp` (`#include "GenerateMusicWindow.h"`), the Edit menu gets the item **directly after
the "Settings" item** - the line after `this, SLOT(showSettingsDialog()));` is exactly
```cpp
	GenerateMusicWindow::addGenerateMusicAction(edit_menu, this);
```

### 10. Your own tests (required, offscreen, fake service only)
- `tests/src/core/GenerateMusicWindowTest.cpp`: QtTest class `GenerateMusicWindowTest`, `QTEST_MAIN`,
  `Engine::init(true)` in `initTestCase`, `Engine::destroy()` in `cleanupTestCase`; an in-process fake ACE Music
  service (`QTcpServer` on 127.0.0.1 answering `/api/identity`, `/api/info` with readiness `ready`, the song
  routes) so the window **reuses** it; WAV fixtures and folders in a `QTemporaryDir`. Slots with exactly these
  names: `fields_are_prefilled_from_the_song` (a song at tempo 128 in 3/4), 
  `generate_is_disabled_while_the_description_is_empty`, `a_song_adds_one_sample_track_at_the_start` (exactly
  one sample track, one clip at 0 holding the written WAV, the POST body incl. `timesignature`),
  `one_undo_removes_the_song`, `cancel_adds_nothing`, `a_failure_text_is_shown_and_nothing_added`,
  `the_credit_line_links_to_ace_music`.
- `AceMusicClientTest`: a new slot `testTimeSignature` (sent when 3, absent when 0).
- `AceMusicServiceTest`: a new slot `testPythonSetting` (`DZ_ACEMUSIC_PYTHON` read; a fake program script sees
  `ACEMUSIC_PYTHON` when `python` is set, and none when it is empty).
No test may start the real ACE Music program, use its models or a network beyond 127.0.0.1.

## Acceptance criteria
- [ ] Only the 13 files of §1 changed; the list lines once each, sorted; the "only gain lines" files only gained.
- [ ] §2: `timesignature` sent only when > 0; `python` from `DZ_ACEMUSIC_PYTHON` / config `python`, passed as
      `ACEMUSIC_PYTHON` only when set; `startWatcher()` as stated and used by `ace-generate` (no `QProcess` left in
      `main.cpp`); `ace-generate` still works against a fake service (paste a run).
- [ ] The window, its widgets, texts, prefill and button rules of §4; the request rules of §5 (tempo bounds 30
      and 300 accepted, 29 and 301 not sent).
- [ ] One take: stage texts in order `Starting ACE Music...`, `Planning`, `Writing music`, `Decoding`, `Done`;
      exactly one new sample track named by the rule with one clip at 0 holding the new `ace-<stamp>.wav`; one
      undo removes it; a second take works; Cancel and close add nothing; every failure text verbatim, nothing
      added; a started service gets its watcher, a reused one none.
- [ ] "Generate music..." directly after "Settings" in the Edit menu; the window opens non-modal (paste a
      screenshot or the `findChild` output of an offscreen run).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), the new slots included.

## Real-run bar
Gate needs-run: the planner runs the built commit in the real LMMS GUI on a virtual display
(agent-build-kit/loop-lmms/e2e/gui.sh) against the real ACE Music service, with a fixed description and settings
frozen by the planner in agent-build-kit/loop-lmms/e2e/bars/WP-1088.HOLDOUT before scoring - this is the
hold-out set, never used while drafting or implementing. PASS when all hold: the fields are prefilled from the
project (its tempo and beats per bar); one Generate adds exactly 1 sample track with 1 clip at the start holding
a new 48 kHz stereo WAV (the service's own sample rate, read as written, not resampled) of the requested length
(+-1 s) that is not silent; the service received the project's tempo and time signature; one Undo removes the
track; Cancel adds nothing; a missing program shows its exact text and adds nothing; the credit line is visible
(screenshot of the window and of the track, and the playable WAV). The planner runs this; the implementer never
starts the real service or generates a song.

## Out of scope - do NOT touch
- Everything except the 13 files of §1. No settings dialog for ACE Music, no retake/repaint/extend, no
  placement at the playhead, no tempo or time-signature change of the project, no own mixer channel, no
  `<aidata>` provenance record, no streaming playback, no batch, no translations beyond `tr()`.
- Changing any WP-1086 behaviour or text other than §2 (the planner may amend the WP-1086 memory check and
  start arguments on the base; keep whatever your base has).
- What happens to a running take when the project is closed or another one loaded (unspecified).

## Git
- Branch `wp-1088-generate-music-window` from commit `250f6132b` (the WP-1086 branch `wp-1086-ace-music-client-service`,
  or the later commit on top of it the planner names) - **not** from `main`.
- One commit; message: `WP-1088: "Generate music..." - one ACE Music song as a new sample track, undoable in one step`.
- Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1088-generate-music-window.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What I did
- 3 new files (`GenerateMusicWindow.h/.cpp`, `GenerateMusicWindowTest.cpp`) and changes to the 10 listed files, as in the task.
- §2: `AceMusicRequest::timesignature` (sent only when > 0); `AceMusicSettings::python` (`DZ_ACEMUSIC_PYTHON`, config
  `acemusic/python`), passed as `ACEMUSIC_PYTHON` only when not empty; `AceMusicService::startWatcher()`, used by
  `ace-generate` (`QProcess` and its include are gone from `main.cpp`). The base's `MemFree:` check and
  `--gpu-memory-utilization 0.06` are untouched.
- Window: one `AceMusicClient` child; each take makes its own `AceMusicService` (parent: the window). Its `ready()` always
  calls `startWatcher()` then `deleteLater()`; the take goes on only if it was not cancelled meanwhile. A take counter
  (`m_take`) silences leftovers of cancelled takes; because the client reports a cancelled song with a late
  `failed("Cancelled")`, `m_staleEndings` counts those and swallows exactly them so they cannot end a newer take.
- Decision: the "Starting ACE Music..." stage changes to "Planning" when the service is ready (and the client starts).
- Decision: the track is created after `addJournalCheckPoint()`; its clip path is stored by LMMS in its relative form
  (`userladspa:...`), so the test compares through `PathUtil::toAbsolute`.

### Acceptance criteria
- Files: `git status` shows only the 13 files plus the task file; `git diff --numstat` of the "only gain" files shows 0
  deletions (main.cpp: 1 added, 15 removed, as §2c says). Both CMake files gained one line each, in sorted place.
- Build and tests: `lz_build.sh $PWD --test --out .../b1088` -> `grep -c "warning:"` of the log = 0;
  `QT_QPA_PLATFORM=offscreen ctest` in `b1088/tests` -> `100% tests passed, 0 tests failed out of 57`
  (GenerateMusicWindowTest 8 slots pass incl. the 7 named ones; AceMusicClientTest `testTimeSignature` and
  AceMusicServiceTest `testPythonSetting` pass).
- `ace-generate` against a fake service (python http server, free port, not 23765):
  `lmms ace-generate --caption "calm piano" -o o.wav --duration 30` -> prints `music 1.00`, `Wrote .../o.wav`, exit 0; the
  fake saw `{"abc":false,"caption":"calm piano","duration":30,"lyrics":"","streaming":false}`.
- Window texts, prefill, tempo bounds 29/30/300/301, stage texts in order (Starting ACE Music..., Planning, Writing
  music, Writing music, Decoding, Done), one track + one clip at 0, one undo, second take, Cancel/close, failure texts
  ("ACE Music program not set", "ACE Music failed: HTTP 500"), credit line, non-modal open: all asserted in
  GenerateMusicWindowTest (offscreen).
- Menu: `GenerateMusicWindow::addGenerateMusicAction(edit_menu, this);` is the line directly after the "Settings"
  item in `src/gui/MainWindow.cpp`; the item itself is tested with a standalone QMenu.
