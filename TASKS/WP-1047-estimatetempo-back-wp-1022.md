---
id: WP-1047
title: estimateTempo() back exactly as WP-1022 shipped it - undo the source changes of WP-1037 and WP-1041
phase: C
status: ready
depends_on: [WP-1022, WP-1037, WP-1041]
estimate_agent_hours: 0.25
human_review: none
touches: [src/core/EstimateTempo.cpp, tests/src/core/EstimateTempoTest.cpp]
---

## Context - why this exists
WP-1022 shipped `lmms::estimateTempo()` (`src/core/EstimateTempo.cpp`). WP-1037 (commit `534eb6314`) changed two
things in it - a correlation value one hop below the fast end of the lag range plus a stricter peak test there, and
scoring every competing lag over its whole multiples - and WP-1041 (commit `13a10fb42`) halved the confidence of a
level the range measures only once. Both were measured on generated fixtures and each one passed its own tests.

The planner then ran the real corpus through the "Detect tempo" menu action (decision of 2026-12-02, after the
hold-out real run): on the 31 demos used while tuning (`data/projects/demos` - the counts below are that run's, not
a count of the directory, which holds more files than it used), WP-1022 answered 16 right and after WP-1037 +
WP-1041 17; on the 7 held-back projects (`data/projects/shorties`, never shown to a drafter) WP-1022 answered 5 right and the
newer version 3 - `DirtyLove` 177 -> 118, `Skiessi-222 100 -> 67`, `sv-DnB-Startup 116 -> 88`; over all 38 songs,
21 right against 20. Neither version ever shows a wrong tempo without the "Not sure" warning. The planner's
decision is to take the two changes back out: **put `estimateTempo` back exactly as WP-1022 shipped it.**

Existing code (read it first, do not rewrite it): `estimateTempo` in `src/core/EstimateTempo.cpp` and its unit tests
in `tests/src/core/EstimateTempoTest.cpp`; the header `include/EstimateTempo.h`, whose documented interface does not
change; the "Detect tempo" action (`src/gui/DetectTempoWindow.cpp`, WP-1027) and its 50 % "Not sure" rule, which stay
exactly as they are. Nothing in this package is new code - it is a restore of a state that is already in this
repository's history.

## Spec - normative (this task file is the contract)

### Files (these 2 source files, plus the task file; stage no others)
- `src/core/EstimateTempo.cpp`
- `tests/src/core/EstimateTempoTest.cpp`

Both files go back to the state they had at commit `d8e8f4e21` (the last commit before `534eb6314`; nothing between
WP-1022 and `d8e8f4e21` touched either file, so that state *is* the WP-1022 state). Do it by restoring those two
paths from that commit -

```
git checkout d8e8f4e21 -- src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp
```

- afterwards `git diff d8e8f4e21 -- src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp` prints nothing,
  and the files are byte-identical to that state: no reformatting, no comment changes, no re-typed equivalent code.
- Do **not** use `git revert 13a10fb42 534eb6314`: `534eb6314` also added `TASKS/WP-1037-estimatetempo-no-answers-stuck.md`,
  and reverting would delete it. `TASKS/WP-1037-estimatetempo-no-answers-stuck.md` and `TASKS/WP-1022-estimatetempo-tempo-audio-buffer.md`
  stay exactly as they are - the task files of those packages are kept.

### What the diff contains, hunk by hunk
1. **The correlation loop starts at the fast range end again**: the loop header is
   `for (std::size_t lag = minLag; lag <= maxLag; ++lag)`, and the name `correlationStart` does not appear anywhere
   in the file - no lag below `minLag` is computed.
2. **The shortest competing lag wins**: the first lag that reaches the octave band and is a local maximum is taken
   with `peak = lag;` followed by `break;`; its left-neighbour test is
   `lag > minLag && correlation[lag] < correlation[lag - 1]`. The level scoring is gone: the name `bestLevelScore`
   does not appear anywhere in the file, and no sum over whole multiples of a lag decides the choice.
3. **The height of the chosen peak is the confidence**: `estimate.confidence = std::min(1.0, correlation[peak]);` is
   the last word on it; `estimate.confidence *= 0.5` does not appear anywhere in the file, so a slow tempo keeps the
   full height of its peak.
4. **The tests that measured those two changes go with them**: the four slots
   `a_slow_energy_swell_does_not_win_at_the_fast_range_end`, `a_three_two_accent_pattern_keeps_the_beat_period`,
   `the_confidence_of_a_level_measured_only_once_is_halved`, `a_level_the_range_sees_coming_back_keeps_its_confidence`
   and the two helpers only they used, `addSlowSwell` and `addBeatAccents`, are removed. The other 16 test slots of
   `EstimateTempoTest.cpp` (20 before, 16 after) stay exactly as they are, and `tests/CMakeLists.txt` is not touched.

### Behaviour of the restored function (measured on the restored tree; both rates)
Fixtures are the ones in `tests/src/core/EstimateTempoTest.cpp`: the click track (a 1-frame impulse every
`60/bpm` seconds, the first one `leadIn` seconds in, 0.6 of the previous sample; white noise of amplitude 0.1 added
to both channels when asked for). The tempo is always inside 60..200 BPM, the confidence inside [0, 1], the beat
frame a frame index inside the buffer, the same buffer measured twice gives the same three numbers, and the buffer
is never modified.

| buffer | answer |
|---|---|
| 140 BPM and 160 BPM click tracks, 6 s, under a slow swell of `0.4 * (0.5 + 0.5 * sin(2 * pi * frame / (sampleRate * 3.2)))` on both channels, at 44100 Hz | 198.768029 BPM for both - exactly the fast range end's own tempo |
| the same at 48000 Hz | 197.368421 BPM for both |
| 130 and 140 BPM click tracks, 12 s, plus a 1-frame impulse of 1.0 at every `(index * 3 / 2 + 0.25)` beats, at 44100 Hz | 172.986748 and 186.198689 BPM |
| the same at 48000 Hz | 173.155469 and 187.171941 BPM |
| 71, 100 and 115 BPM click tracks with noise 0.1, 6 s, at 44100 Hz | 70.913917, 99.950316, 114.889564 BPM; confidence 0.710396, 0.707786, 0.851224 |
| the same at 48000 Hz | 70.957250, 99.954927, 114.830498 BPM; confidence 0.695457, 0.693417, 0.849072 |
| 128 BPM click track, 6 s, 48000 Hz - stereo, channel 0 only, channel 1 only, and anti-phase (`right() = -left()`, 440-sample clicks) | 127.900004 BPM in all four cases |
| 128 BPM click track, 6 s, 44100 Hz | 127.875340 BPM |
| 128 BPM click track, 20 s, the first click 12 s in: 44100 Hz / 48000 Hz | 127.933218 BPM (beat frame 11869, 12.1 ms off the click grid) / 127.937835 BPM (beat frame 12969, 11.1 ms off) |
| 128 BPM in exactly 88320 frames at 44100 Hz, or exactly 96000 frames at 48000 Hz - the shortest buffer that gets an answer | 127.564961 and 127.804805 BPM; one frame less gives no tempo at all |
| silence, a constant 0.5 signal, a 0.3 s buffer, `sampleRate` 0, `sampleRate` -48000, and a null buffer with `frames` 0 | no tempo (a `std::nullopt`), and the null buffer is never read |

The two rows at the top are the two weaknesses WP-1037 set out to fix, and they come back with this revert: a slow
loud/quiet swell answers at the fast end of the range, and a 3-in-2 accent pattern is read a fourth above its beat.
That is the point of the package, not an oversight - on the real corpus the state before those fixes answered more
songs right. On band-like generated material (kick on the beat, hat on the off-beat, a low note every two beats, a
swelled pad) both versions answer wrong - 100 BPM reads as 62.087622-62.530773 or 188.897239-193.078347, 128 BPM
reads as 72.276270-73.516627 - and every one of those answers carries a confidence between 0.143 and 0.455, under
the 50 % mark the "Detect tempo" window prints "Not sure" at.

## Acceptance criteria
- [ ] `git diff d8e8f4e21 -- src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp` prints nothing
      (paste the command and its empty output).
- [ ] `git diff --name-only <base>` lists exactly `src/core/EstimateTempo.cpp` and `tests/src/core/EstimateTempoTest.cpp`
      (plus `TASKS/WP-1047-estimatetempo-back-wp-1022.md`); `TASKS/WP-1037-estimatetempo-no-answers-stuck.md` is
      still in the tree and unchanged.
- [ ] `grep -c 'correlationStart\|bestLevelScore' src/core/EstimateTempo.cpp` prints `0`, and
      `grep -c 'estimate.confidence \*= 0.5' src/core/EstimateTempo.cpp` prints `0`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), `EstimateTempoTest` and
      `DetectTempoWindowTest` included - paste the ctest summary line.
- [ ] Evidence of the restored behaviour: with a scratch QtTest (not committed) over the fixtures of the table
      above, the answers match the table - in particular 198.768029 / 197.368421 BPM under the slow swell,
      172.986748 and 186.198689 BPM for the accent fixtures at 44100 Hz, and a confidence above 0.6 for the
      71, 100 and 115 BPM tracks. Paste the numbers.

## Out of scope - do NOT touch
- Any file except the two above. `include/EstimateTempo.h`, `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`,
  `src/gui/DetectTempoWindow.cpp`, `include/DetectTempoWindow.h`, `src/gui/clips/SampleClipView.cpp`,
  `src/gui/CMakeLists.txt` and `tests/src/core/DetectTempoWindowTest.cpp` stay exactly as they are: the "Detect
  tempo" action, its 50 % "Not sure" rule and its tests are not part of this package.
- No TASKS file of another package is edited or deleted.
- No new idea, no third fix, no partial revert ("keep the fast-range-end fix, drop the level scoring"), no
  reformatting, no comment rewrite, no extra test of your own in these two files. The restored state is the
  deliverable; if you think the revert is wrong, write a `PROPOSE:` note in the handoff report instead of coding it.

## Git
- Branch `wp-1047-estimatetempo-back-wp-1022` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1047: estimateTempo - back to the WP-1022 version, undoing WP-1037 and WP-1041`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1047-estimatetempo-back-wp-1022.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Done as specified: the two paths restored from `d8e8f4e21`, nothing else touched, no reformatting, no extra tests.
Branch `wp-1047-estimatetempo-back-wp-1022` from the integration HEAD (`68da5a5c5`), one commit, not pushed.

### How it was done

```
git checkout -b wp-1047-estimatetempo-back-wp-1022        # from HEAD 68da5a5c5, main not touched
git checkout d8e8f4e21 -- src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp
```

Confirmed first that `d8e8f4e21` is the WP-1022 state of these two files - `git diff --stat d8e8f4e21 b891257bc --
src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp` prints nothing, and
`git log --oneline -- src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp` shows only
`13a10fb42` (WP-1041), `534eb6314` (WP-1037) and `b891257bc` (WP-1022) as the commits that ever touched them.
No `git revert` was used.

### Acceptance criteria

**1. Byte-identical to `d8e8f4e21`:**

```
$ git diff d8e8f4e21 -- src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp
$
```

(empty - the command printed nothing)

**2. Exactly the two files changed, the other packages' task files kept:**

```
$ git diff --name-only HEAD
src/core/EstimateTempo.cpp
tests/src/core/EstimateTempoTest.cpp
$ git status --porcelain TASKS/
?? TASKS/WP-1047-estimatetempo-back-wp-1022.md
$ ls -1 TASKS/WP-1037-estimatetempo-no-answers-stuck.md TASKS/WP-1022-estimatetempo-tempo-audio-buffer.md
TASKS/WP-1022-estimatetempo-tempo-audio-buffer.md
TASKS/WP-1037-estimatetempo-no-answers-stuck.md
$ git diff --stat HEAD -- TASKS/WP-1037-estimatetempo-no-answers-stuck.md
$
```

(no diff: that task file is unchanged; the only entry under `TASKS/` is this new WP-1047 file. `git diff --name-only
HEAD` printed the two source files before the commit; after committing, `git show --name-only` lists those two plus
`TASKS/WP-1047-estimatetempo-back-wp-1022.md` - see the commit below.)

**3. The two changes are gone:**

```
$ grep -c 'correlationStart\|bestLevelScore' src/core/EstimateTempo.cpp
0
$ grep -c 'estimate.confidence \*= 0.5' src/core/EstimateTempo.cpp
0
```

and the loop header is `for (std::size_t lag = minLag; lag <= maxLag; ++lag)` (`src/core/EstimateTempo.cpp:174`), the
peak choice is the shortest competing lag with `peak = lag; break;` and the left-neighbour test
`lag > minLag && correlation[lag] < correlation[lag - 1]` (lines 209-225), and the confidence is
`estimate.confidence = std::min(1.0, correlation[peak]);` (line 287). The four WP-1037/WP-1041 slots and the helpers
`addSlowSwell` / `addBeatAccents` are gone (`grep -c` over those six names in the test file prints `0`); the restored
test file has 16 `private slots` entries, as the spec counts it. `tests/CMakeLists.txt` was not touched.

**4. Build warning-free, every unit test passes** - `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test`
(build dir `build/lzb.8aau9p`, log `build/lzb.8aau9p/lz_build.log`):

```
$ grep -c 'warning:' build/lzb.8aau9p/lz_build.log
0
...
15/38 Test #17: EstimateTempoTest ................   Passed    0.60 sec
25/38 Test #13: DetectTempoWindowTest ............   Passed    3.22 sec
...
100% tests passed, 0 tests failed out of 38

Total Test time (real) =  23.16 sec
```

`EstimateTempo.cpp.o` and `EstimateTempoTest.cpp.o` were rebuilt in that run (`Building CXX object
src/CMakeFiles/lmmsobjs.dir/core/EstimateTempo.cpp.o`, `.../tests/CMakeFiles/EstimateTempoTest.dir/src/core/EstimateTempoTest.cpp.o`),
so the numbers below and these tests are from the restored tree. The only lines in the log matching "Warning" are two
upstream `lrelease` locale notices (`dropping duplicate messages in 'data/locale/bs.qm'` / `sr.qm`), no compiler
warning.

**5. Restored behaviour, measured on the restored tree.** Scratch QtTest
`<workspace>/scratch/wp1047/ScratchEvidenceTest.cpp` (not committed; it compiles the repo's
`src/core/EstimateTempo.cpp` directly and rebuilds the fixtures of the table, with `addSlowSwell` and
`addBeatAccents` copied verbatim out of `13a10fb42:tests/src/core/EstimateTempoTest.cpp`):

```
$ QT_QPA_PLATFORM=offscreen <workspace>/scratch/wp1047/ScratchEvidenceTest
QINFO : slow_swell_row() 140.000000 BPM click + slow swell, 44100 Hz -> bpm 198.768029, confidence 0.588585, beatFrame 256
QINFO : slow_swell_row() 160.000000 BPM click + slow swell, 44100 Hz -> bpm 198.768029, confidence 0.576035, beatFrame 256
QINFO : slow_swell_row() 140.000000 BPM click + slow swell, 48000 Hz -> bpm 197.368421, confidence 0.576818, beatFrame 256
QINFO : slow_swell_row() 160.000000 BPM click + slow swell, 48000 Hz -> bpm 197.368421, confidence 0.563267, beatFrame 256
QINFO : accent_row() 130.000000 BPM click + 3-in-2 accents, 44100 Hz -> bpm 172.986748, confidence 0.339465, beatFrame 4281
QINFO : accent_row() 140.000000 BPM click + 3-in-2 accents, 44100 Hz -> bpm 186.198689, confidence 0.283830, beatFrame 3749
QINFO : accent_row() 130.000000 BPM click + 3-in-2 accents, 48000 Hz -> bpm 173.155469, confidence 0.385165, beatFrame 5216
QINFO : accent_row() 140.000000 BPM click + 3-in-2 accents, 48000 Hz -> bpm 187.171941, confidence 0.333612, beatFrame 5386
QINFO : noise_row() 71.000000 BPM click + noise 0.1, 44100 Hz -> bpm 70.913917, confidence 0.710396, beatFrame 29
QINFO : noise_row() 100.000000 BPM click + noise 0.1, 44100 Hz -> bpm 99.950316, confidence 0.707786, beatFrame 133
QINFO : noise_row() 115.000000 BPM click + noise 0.1, 44100 Hz -> bpm 114.889564, confidence 0.851224, beatFrame 7
QINFO : noise_row() 71.000000 BPM click + noise 0.1, 48000 Hz -> bpm 70.957250, confidence 0.695457, beatFrame 84
QINFO : noise_row() 100.000000 BPM click + noise 0.1, 48000 Hz -> bpm 99.954927, confidence 0.693417, beatFrame 136
QINFO : noise_row() 115.000000 BPM click + noise 0.1, 48000 Hz -> bpm 114.830498, confidence 0.849072, beatFrame 24814
QINFO : channels_row() 128 BPM stereo, click width 440, 48000 Hz -> bpm 127.900004, confidence 0.968700, beatFrame 0
QINFO : channels_row() 128 BPM channel 0 only, click width 440, 48000 Hz -> bpm 127.900004, confidence 0.968700, beatFrame 0
QINFO : channels_row() 128 BPM channel 1 only, click width 440, 48000 Hz -> bpm 127.900004, confidence 0.968700, beatFrame 0
QINFO : channels_row() 128 BPM anti-phase, click width 440, 48000 Hz -> bpm 127.900004, confidence 0.968700, beatFrame 0
QINFO : plain_128_row() 128 BPM click track, 1-frame clicks, 44100 Hz -> bpm 127.875340, confidence 0.905823, beatFrame 0
QINFO : long_lead_in_row() 128 BPM, 20 s, first click 12 s in, 44100 Hz -> bpm 127.933218, confidence 0.874573, beatFrame 11869
QINFO : long_lead_in_row() 128 BPM, 20 s, first click 12 s in, 48000 Hz -> bpm 127.937835, confidence 0.932733, beatFrame 12969
QINFO : shortest_buffer_row() 128 BPM in exactly 88320 frames at 44100 Hz -> bpm 127.564961, confidence 1.000000, beatFrame 0
QINFO : shortest_buffer_row() 88319 frames at 44100 Hz -> no tempo
QINFO : shortest_buffer_row() 128 BPM in exactly 96000 frames at 48000 Hz -> bpm 127.804805, confidence 1.000000, beatFrame 0
QINFO : shortest_buffer_row() 95999 frames at 48000 Hz -> no tempo
QINFO : no_result_row() silence, 6 s at 44100 Hz -> no tempo
QINFO : no_result_row() a constant 0.5, 6 s at 44100 Hz -> no tempo
QINFO : no_result_row() silence, 6 s at 48000 Hz -> no tempo
QINFO : no_result_row() a constant 0.5, 6 s at 48000 Hz -> no tempo
QINFO : no_result_row() a 0.3 s buffer, 44100 Hz -> no tempo
QINFO : no_result_row() sampleRate 0 -> no tempo
QINFO : no_result_row() sampleRate -48000 -> no tempo
QINFO : no_result_row() a null buffer with 0 frames -> no tempo, never read
Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 139ms
```

Every number in the table reproduces, at both rates: 198.768029 / 197.368421 under the slow swell for both the 140 and
the 160 BPM track, 172.986748 and 186.198689 for the accents at 44100 Hz (and 173.155469 / 187.171941 at 48000 Hz),
the six noisy-track tempos and confidences to the last printed digit, 127.900004 for all four channel variants,
127.875340 at 44100 Hz, the two 20 s lead-in answers with beat frames 11869 and 12969, the two shortest-buffer tempos
with no answer one frame below, and no tempo for silence, a constant 0.5, 0.3 s, `sampleRate` 0, `sampleRate` -48000
and the null buffer. The confidences of the 71, 100 and 115 BPM tracks are 0.710396 / 0.707786 / 0.851224 at 44100 Hz
and 0.695457 / 0.693417 / 0.849072 at 48000 Hz - all above 0.6, so a slow tempo keeps the full height of its peak
(WP-1041's halving would have put the two 70s and the 100 below 0.5, where "Detect tempo" prints "Not sure").

Two notes on the scratch fixtures, for whoever re-runs it: the table's `127.875340` row is the plain 1-frame click
track (a 440-sample-burst version of that fixture reads 127.830319, and the scratch file does not claim otherwise);
the 44100-Hz variants of the 48000-Hz `127.900004` channel row give 127.875340, which is that rate's own answer for
the same fixture.

### Git

```
$ git add src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp TASKS/WP-1047-estimatetempo-back-wp-1022.md
$ git commit   # WP-1047: estimateTempo - back to the WP-1022 version, undoing WP-1037 and WP-1041
$ git show --stat --oneline HEAD
WP-1047: estimateTempo - back to the WP-1022 version, undoing WP-1037 and WP-1041
 TASKS/WP-1047-estimatetempo-back-wp-1022.md | 292 ++++++++++++++++++++++++++++
 src/core/EstimateTempo.cpp                  |  88 ++----------
 tests/src/core/EstimateTempoTest.cpp        | 223 ------------------------------
```

Not pushed, not merged; nothing outside the two files and this task file was staged; the working tree is clean
(`build/` is git-ignored).

No `PROPOSE:` note: the planner's measurement is the reason for the revert, and this package only carries it out. One
observation worth recording for the next tempo package rather than acting on here: the scratch run shows the
WP-1041 halving was the change that moved those three noisy click fixtures under the 50 % "Not sure" mark, so the
corpus difference the planner measured between the two versions is at least partly a difference in *which answers are
shown*, not only in which tempo is picked.
