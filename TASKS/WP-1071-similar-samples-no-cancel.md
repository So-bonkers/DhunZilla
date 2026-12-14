---
id: WP-1071
title: Similar samples window - the Cancel button is hidden once its search ends, and shows again for the next search
phase: F
status: ready
depends_on: [WP-1062]
estimate_agent_hours: 0.5
human_review: none
touches: [src/gui/SimilarSamplesWindow.cpp, tests/src/core/SimilarSamplesWindowTest.cpp]
---

## Context - why this exists
UX nit seen in the WP-1052 real run (2026-12-13, the same run that produced the window size and the column widths in
`src/gui/SimilarSamplesWindow.cpp`). In the **Similar samples** window (`include/SimilarSamplesWindow.h`,
`src/gui/SimilarSamplesWindow.cpp`, from WP-1062) the index build finishes, the 10 rows appear and the progress bar
sits at 100% - and the Cancel button is still sitting there, greyed out, inviting a click that does nothing. It must
disappear when the search is over.

Read the existing code first; everything you need is already there:
`SimilarSamplesWindow::finish()` (reached from `tick()` when the worker's future is ready - it already calls
`m_cancelButton->setEnabled(false)` and then either writes "No similar samples found." and returns, or fills the tree
and writes `tr("Samples that sound like %1:")`), `SimilarSamplesWindow::cancel()` (the user path and `closeEvent()`;
it starts with `if (!m_building) { return; }` and already calls `m_cancelButton->setEnabled(false)`), the constructor
(which creates `m_cancelButton = new QPushButton{tr("Cancel"), this}` and connects `clicked` to `cancel()`), and the
existing test `tests/src/core/SimilarSamplesWindowTest.cpp` (its `writeWav()` / `makeFolder()` fixtures and its
`cancel_stops_the_build()` slot, which already asserts that the button is NOT enabled after `cancel()` - that slot
must keep passing, so hiding alone is not enough).

**Decision for this package (do not re-decide it): hide the button, and keep it disabled.** Hiding alone would break
the existing test and would leave a hidden-but-focusable button; disabling alone is the behaviour that is being
reported as wrong. So every end of a search does BOTH: `setEnabled(false)` (already there) and `setVisible(false)`
(your addition).

## Spec - normative (this task file is the contract)

### Files (these 2 source files, plus the task file; stage no others)
- `src/gui/SimilarSamplesWindow.cpp` - only the Cancel button state, in `cancel()` and in `finish()`. Add
  `m_cancelButton->setVisible(false);` directly after the existing `m_cancelButton->setEnabled(false);` in **each** of
  the two functions (2 added lines; change or delete nothing else in this file). Keep LMMS's style (tabs, braces as
  in the surrounding file).
- `tests/src/core/SimilarSamplesWindowTest.cpp` - add exactly ONE new test slot, named
  `cancel_button_only_shown_while_indexing`, at the end of the class (after
  `the_event_loop_does_not_stall_while_a_long_file_is_indexed`). Add it only: do not change or delete any existing
  line of that file. Use the file's existing `writeWav()` / `makeFolder()` helpers and a `QTemporaryDir`.
- **No other file.** Do not touch `include/SimilarSamplesWindow.h` (no new member, no new method), `src/gui/FileBrowser.cpp`,
  `src/core/SampleIndex.cpp`, `src/gui/CMakeLists.txt` or `tests/CMakeLists.txt` (the test file already exists), and
  do not add a new test file.

### The rule (observable through the existing public interface only)
The Cancel button is shown exactly while the window's search is running.

| moment | Cancel button |
|---|---|
| after the constructor, `isBuilding()` true | visible **and** enabled |
| `finish()` - the index ended and the results are shown | hidden **and** disabled |
| `finish()` - the index ended with no match ("No similar samples found.") | hidden **and** disabled |
| `finish()` - the index build itself failed (the folder is not there any more) | hidden **and** disabled |
| `cancel()` - the user cancelled, or the window was closed | hidden **and** disabled |

1. `finish()` hides and disables the Cancel button **before** it writes any rows or status text, so both of its ends
   are covered: the case with rows, and the "No similar samples found." case, which returns early. Do not put the
   hiding after that `return`.
   A failed index build is the same end: `SampleIndex::build` returns false when the root folder is not a directory,
   `finish()` takes the same empty-matches branch, the status reads "No similar samples found.", no row appears and
   no cache file is written - and the Cancel button is hidden and disabled there too.
2. `cancel()` (reached by the button's `clicked` signal and by `closeEvent()`) hides and disables it as well.
3. Keep the existing `setEnabled(false)` in both places.
4. Clicking Cancel while the search runs must still cancel it: the button stays visible **and enabled** until the
   search ends, and the `clicked` -> `cancel()` connection is unchanged.
5. After the search ended, `cancel()` stays a no-op - keep the existing `if (!m_building) { return; }` guard. The
   status text and the rows keep exactly what `finish()` wrote ("Samples that sound like <name>:", or "No similar
   samples found.", or "Cancelled." for a cancelled search).
6. **Nothing else in the window changes.** The progress bar, the result tree and the status label stay visible with
   what they had at the end: after a successful build of N files the progress bar reads `value() == maximum()` with
   `maximum() == N` (measured: a folder of 6 wav files -> `maximum() == 6`, `value() == 6` and 5 rows, because the
   query file itself is never one of the matches; the file's own `makeFolder()` fixture indexes 14 files ->
   `maximum() == 14` and 10 rows). Do not hide, clear, reset or remove any of them, and do not re-layout the window.
7. One window runs exactly one search: its constructor starts it and there is no restart-search API - **do not add
   one**. "Show it again when a new search starts" therefore means: every newly constructed `SimilarSamplesWindow`
   (the file browser's *Find similar samples* calls `SimilarSamplesWindow::findSimilar`, which creates a new window
   per click, and the index cache makes the second one fast) starts with the Cancel button visible and enabled while
   it indexes, and hides it again when its own search ends. Re-showing a window whose search has ended is **not** a
   new search: `close()` only hides the window, so after `close()` and `show()` again the rows are still listed and
   the Cancel button is still hidden and disabled.

### The new test slot
`cancel_button_only_shown_while_indexing` must wait for the build with `QTRY_VERIFY_WITH_TIMEOUT` and assert both ends
with the button found by `window.findChild<QPushButton*>()` (call `window.show()` first):
- while indexing (`isBuilding()` true, no rows yet): `isVisible()` and `isEnabled()` both true;
- after the search ended, with the rows in and the progress bar still visible with `value() == maximum()`:
  `!isVisible()` and `!isEnabled()`;
- and the same pair again for a second, freshly constructed window over the same folder (the next search shows the
  button again, then hides it when it ends).

## Acceptance criteria
- [ ] `SimilarSamplesWindowTest::cancel_button_only_shown_while_indexing` (new slot) passes: Cancel visible+enabled
      while indexing, hidden+disabled once the results show, visible+enabled again in a new window.
- [ ] Every existing slot of `SimilarSamplesWindowTest` still passes unchanged, including `cancel_stops_the_build`
      (paste the `ctest`/test output).
- [ ] The button is hidden and disabled on every end of a search - results shown, no match, a failed index build,
      and a user cancel - and a click on it while indexing still cancels.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Anything except the 2 files above: no `SimilarSamplesWindow.h`, no `FileBrowser.cpp`, no `SampleIndex`/
  `SampleDescriptor` change, no CMakeLists change, no new test file.
- No restart/re-search API, no new window or widget, no keyboard shortcut, no tooltip, no styling, no change to the
  progress bar, tree or status label (their text and values stay exactly as now), no change to the window size or
  column widths.

## Git
- Branch `wp-1071-hide-cancel-when-results-show` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1071: hide the Cancel button of the similar samples window once its search ends`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1071-hide-cancel-when-results-show.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What changed (exactly the 2 files in the spec)
- `src/gui/SimilarSamplesWindow.cpp` - 2 added lines, nothing else:
  `m_cancelButton->setVisible(false);` directly after the existing `setEnabled(false);` in `cancel()` and in
  `finish()` (in `finish()` it is before `m_future.get()`, i.e. before any row or status text is written, so the
  "No similar samples found." early return is covered too).
- `tests/src/core/SimilarSamplesWindowTest.cpp` - one new slot
  `cancel_button_only_shown_while_indexing` at the end of the class, +56 lines, no existing line changed
  (the `#include` block and every existing slot are byte-identical to before).
- Nothing else: no header change, no CMakeLists change, no new test file, no FileBrowser/SampleIndex change.

`git diff --stat` at the end of the work:
```
 src/gui/SimilarSamplesWindow.cpp            |  2 ++
 tests/src/core/SimilarSamplesWindowTest.cpp | 56 +++++++++++++++++++++++++++++
 2 files changed, 58 insertions(+)
```

### Acceptance criterion 1 - the new slot passes
`export QT_QPA_PLATFORM=offscreen; <B>/tests/SimilarSamplesWindowTest` (B below):
```
********* Start testing of SimilarSamplesWindowTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : SimilarSamplesWindowTest::initTestCase()
PASS   : SimilarSamplesWindowTest::cache_file_path_rule()
PASS   : SimilarSamplesWindowTest::lists_the_ten_nearest()
PASS   : SimilarSamplesWindowTest::cancel_stops_the_build()
PASS   : SimilarSamplesWindowTest::double_click_previews()
PASS   : SimilarSamplesWindowTest::blocked_gui_thread_lets_the_worker_finish_at_most_one_file()
PASS   : SimilarSamplesWindowTest::the_event_loop_does_not_stall_while_a_long_file_is_indexed()
PASS   : SimilarSamplesWindowTest::cancel_button_only_shown_while_indexing()
PASS   : SimilarSamplesWindowTest::cleanupTestCase()
Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 4209ms
```
The slot asserts, for a `makeFolder()` folder: while indexing (`isBuilding()` true, `rowCount() == 0`) the button is
`isVisible()` **and** `isEnabled()`; after the search `rowCount() == 10`, the status is
`Samples that sound like r2.wav:`, the progress bar is still visible with `maximum() == 14` and `value() == 14`, and
the button is `!isVisible()` and `!isEnabled()`; after `close()` + `show()` the rows are still there and the button is
still hidden and disabled; and a second freshly constructed window over the same folder shows the button visible and
enabled while it indexes, then hidden and disabled again.

### Acceptance criterion 2 - every existing slot still passes
Same run as above: `cancel_stops_the_build()` (which asserts `!isEnabled()` after `cancel()`) and all other slots
PASS, unchanged. Through ctest:
```
      Start 45: SimilarSamplesWindowTest
47/57 Test #45: SimilarSamplesWindowTest .........   Passed    4.20 sec
```
```
$ ctest --test-dir <B>/tests -R '^SimilarSamplesWindowTest$'
1/1 Test #45: SimilarSamplesWindowTest .........   Passed    4.24 sec
100% tests passed, 0 tests failed out of 1
```

### Acceptance criterion 3 - hidden + disabled on every end, and a click still cancels
The committed slot covers the "results shown" end and the user-cancel enable/disable end (via the existing
`cancel_stops_the_build`). For the other rows of the spec table I ran a **temporary** extra slot
`TEMP_probe_other_ends` in the test file (plus a temporary `#include <QLabel>`), then reverted the file - it is **not**
part of the commit. Its run (`--target SimilarSamplesWindowTest`, then `<B>/tests/SimilarSamplesWindowTest`):
```
PASS   : SimilarSamplesWindowTest::cancel_button_only_shown_while_indexing()
PASS   : SimilarSamplesWindowTest::TEMP_probe_other_ends()
PASS   : SimilarSamplesWindowTest::cleanupTestCase()
Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 4396ms
```
That probe asserted, with the window shown and the button found by `findChild<QPushButton*>()`:
- no match (a folder holding one lonely file): status `No similar samples found.`, `rowCount() == 0`, button visible
  and enabled while indexing, then hidden and disabled;
- a failed index build (root folder does not exist): the same status, no rows, **no cache file written**
  (`!QFileInfo::exists(...)`), button hidden and disabled;
- a real `button->click()` while indexing: `isBuilding()` false, status `Cancelled.` and still `Cancelled.` after
  300 ms - so the `clicked` -> `cancel()` connection still works - button hidden and disabled, while the progress bar,
  the tree and every `QLabel` of the window stay `isVisible()`.
After the revert, `grep -c "TEMP_probe\|QLabel"` over the test file printed `0`.

### Acceptance criterion 4 - warning-free build, all unit tests pass
`B=$(QT_QPA_PLATFORM=offscreen bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)` ->
exit 0, `B=/home/shubhankar_dgx/qwen-scratch/par/WP-1071-similar-samples-no-cancel/build/lzb.X1H3uZ`:
```
56/57 Test #48: SplitAndTranscribeWindowTest .....   Passed   21.01 sec
57/57 Test #56: TranscribeJobTest ................   Passed   19.67 sec

100% tests passed, 0 tests failed out of 57

Total Test time (real) =  35.33 sec
```
`grep -cE "warning:|error:" $B/lz_build.log` -> `0` (no compiler warnings or errors anywhere in the build).

### Notes
- The Git section names `TASKS/WP-1071-hide-cancel-when-results-show.md`; the task file actually installed in this
  worktree is `TASKS/WP-1071-similar-samples-no-cancel.md`, and that is the file committed with the handoff filled.
- `PROPOSE:` nothing - nothing outside the 2 files needed to change.
- Branch `wp-1071-hide-cancel-when-results-show` from the checkout's HEAD; not pushed, not merged.

