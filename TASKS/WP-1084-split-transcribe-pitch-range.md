---
id: WP-1084
title: "Split and transcribe - ask the transcriber for the pitch band each stem actually lives in (bass 30-400 Hz, vocals 75-1100 Hz, drums and other unbounded)"
phase: B
status: ready
depends_on: [WP-1045, WP-1056]
estimate_agent_hours: 0.5
human_review: none
touches: [include/SplitAndTranscribeWindow.h, src/gui/SplitAndTranscribeWindow.cpp, tests/src/core/SplitAndTranscribeWindowTest.cpp]
---

## Context - why this exists

`SplitAndTranscribeWindow` (WP-1056, on `main`) splits a sample clip into the four Demucs stems and then runs one
`ai::TranscribeJob` per checked stem, on the stem file the split wrote. Those jobs send no pitch range, so Basic Pitch
searches its whole band for every stem - which is why the bass track comes back with cymbals and vocal overtones in
it. WP-1045 put the switch on the job: `TranscribeJob::setPitchRange( double minHz, double maxHz )` makes that job's
submit carry `params.opts` with the two numbers `min_hz` and `max_hz`; a job that was never given a range sends no
`opts` at all and the transcriber keeps its own band. This package is the caller: one table from stem name to band,
and one call in the chain.

Existing code to read first and reuse (do not reimplement, do not restructure):
- `include/SplitAndTranscribeWindow.h` / `src/gui/SplitAndTranscribeWindow.cpp` as they are on `main`:
  `stemNames()` (the four names, `bass`, `drums`, `other`, `vocals`), `stemBox()`, `start()` (which reads the boxes
  once into `m_todo`), `nextStep()` (which takes the next stem, finds the `StemBundleEntry` of that name, builds
  `auto job = new ai::TranscribeJob( m_port, entry->filePath );`, `adoptJob( job )`, connects `failed`, then
  `job->start()`).
- `include/TranscribeJob.h` - `setPitchRange()` / `hasPitchRange()` (WP-1045). The submit is deferred by `start()`,
  but a range is only a range once it was stored, so set it before starting.
- the `FakeSidecar`, `pumpUntil()`, `writeWav()`, `writeFixture()`, `enqueueSplit()`, `enqueueTranscribe()` and
  `newClip()` helpers already in `tests/src/core/SplitAndTranscribeWindowTest.cpp`; `fake.request(<n>)` is how a test
  reads back the bytes of request number `<n>` (the existing slot
  `the_checked_stems_are_transcribed_one_after_another()` already does `fake.request(0).contains("clip.wav")`).

Measured on this base (`d7c67770d2fe`) with the reference of this task: a four-stem chain (`bass`, `drums`, `other`,
`vocals` all checked) sends 10 requests - 2 for the split, then a submit and one status per stem, in check-box order.
The four submit bodies are exactly these (`<dir>` is the test's temporary directory):
```
{"backend":"basicpitch","params":{"audio_path":"<dir>/bass.wav","opts":{"max_hz":400,"min_hz":30}},"task":"transcribe"}
{"backend":"basicpitch","params":{"audio_path":"<dir>/drums.wav"},"task":"transcribe"}
{"backend":"basicpitch","params":{"audio_path":"<dir>/other.wav"},"task":"transcribe"}
{"backend":"basicpitch","params":{"audio_path":"<dir>/vocals.wav","opts":{"max_hz":1100,"min_hz":75}},"task":"transcribe"}
```
Two facts about Qt 5.15's JSON writer, which is why every probe here PARSES the recorded body instead of comparing
text: `QJsonObject` writes its keys sorted (`"max_hz"` before `"min_hz"`, `"opts"` after `"audio_path"`), and a double
with no fractional part is written without a decimal point (`30.0` comes out as `30`).

## Spec - normative (this task file is the contract)

### 1. Files (exactly these three source files, plus this task file)
- `include/SplitAndTranscribeWindow.h` - the new static member and the includes it needs (`<optional>`, `<utility>`;
  at most 60 lines added, at most 10 deleted).
- `src/gui/SplitAndTranscribeWindow.cpp` - its definition and the one call in `nextStep()` (at most 90 lines added,
  at most 10 deleted).
- `tests/src/core/SplitAndTranscribeWindowTest.cpp` - your new slots, appended. This file is checked with `additive`:
  **not one existing line may be deleted or modified**, so keep every existing slot, helper and include exactly as it
  is and only add.

Nothing else. No new file, no line in any `CMakeLists.txt`, and these stay byte-for-byte as on `main`:
`include/AudioToMidiProgressWindow.h`, `src/gui/AudioToMidiProgressWindow.cpp`, `include/TranscribeJob.h`,
`src/core/TranscribeJob.cpp`, `include/SidecarProgressWindow.h`, `src/gui/SidecarProgressWindow.cpp`,
`include/StemSplitProgressWindow.h`, `src/gui/StemSplitProgressWindow.cpp`, `include/StemSplitJob.h`,
`src/core/StemSplitJob.cpp`, `include/StemBundle.h`, `src/gui/clips/SampleClipView.cpp`, `src/core/CMakeLists.txt`,
`src/gui/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/src/core/AudioToMidiProgressWindowTest.cpp`,
`tests/src/core/TranscribeJobTest.cpp`, `tests/src/core/StemSplitProgressWindowTest.cpp`.

### 2. The interface, in `include/SplitAndTranscribeWindow.h`
Add this public static member of `lmms::gui::SplitAndTranscribeWindow`, spelled exactly like this:

```cpp
	static std::optional<std::pair<double, double>> stemPitchRange( const QString& stem );
```

It is defined out of line in `src/gui/SplitAndTranscribeWindow.cpp` as `SplitAndTranscribeWindow::stemPitchRange(
const QString& stem )`, like every other member of this class. No other public member, no parameter default, no
overload taking a `StemBundleEntry`, no setter, nothing stored in the window: the function is pure - it reads only
`stem`. It needs no engine, no widget and no sidecar.

### 3. The table - which stem gets which band
The stem name is compared **exactly**: same characters, same case, no trimming, no prefix or substring matching.

| `stem` | return value | why |
| --- | --- | --- |
| `bass` | a range of `30.0` to `400.0` Hz | the low B of a 5-string bass is B0 = 30.87 Hz; the top of a usable single-line bass part is around G4 = 392 Hz, so 400 Hz leaves a little room above it |
| `vocals` | a range of `75.0` to `1100.0` Hz | about D2 = 73.42 Hz up to about C#6 = 1108.73 Hz |
| `drums` | **no range** | unpitched: bounding it would only hide its own content |
| `other` | **no range** | whatever is left is too wide to bound |
| anything else | **no range** | a name that is not one of the four is not this table's business |

"no range" is `std::nullopt` - not `{0.0, 0.0}`, not `{30.0, 400.0}`, not an empty pair. The pair's `first` is the
LOW bound and its `second` the HIGH bound, as `TranscribeJob::setPitchRange( minHz, maxHz )` takes them: bass is
`30.0, 400.0` and vocals is `75.0, 1100.0`, never the other way round. Unknown names include the empty string, a
different case (`Bass`, `Vocals`), a leading or trailing space (`bass `), a longer word that starts with a stem
(`bassline`, `vocals2`) and any other stem a different sidecar might write (`keys`, `residual`).

### 4. `nextStep()` asks for that band, per stem, before starting the job
In `nextStep()`, after the `TranscribeJob` has been created for that stem and **before `job->start()`**, put the
stem's band on that job:

```cpp
	if( const auto range = stemPitchRange( stem ) )
	{
		job->setPitchRange( range->first, range->second );
	}
```

Consequences, all of them tested:
- The band is the band **of that stem**, looked up from the same `stem` string the step is about to use - not from
  the position in the list, not from the first or last todo, not from the stem file's name.
- A stem with no band gets **no `setPitchRange()` call at all**, so its submit carries no `"opts"` key.
- The chain may be started again in the same window: every job of every chain gets the same band again.
- `stemPitchRange()` is called on the stem's own name, once per step; it changes nothing in the window.

The submit's body is what `TranscribeJob` (WP-1045) already builds - you do not touch that class, and the four
bodies above are what your chain must produce.

### 5. Everything else stays exactly as it is
`stemNames()`, the four boxes and which one is checked at first, `start()` (port and boxes read once), the step texts
(`Splitting stems...`, `Transcribing <stem> (<k> of <n>)...`), the percent rule, the chain order (check-box order),
the messages (`transcribe <stem>: ...`, `transcribe <stem>: the split produced no stem named <stem>`), the failure
rule (a failure ends the chain and keeps what arrived), Cancel / close / clip destroyed, the hide at the clean end,
the "Split stems" mute rule and one note track per stem named after the stem: all unchanged. The same chain that
used to send 10 requests and add 4 stem tracks plus 4 note tracks still sends 10 requests and adds those same 8
tracks. Every existing slot of `SplitAndTranscribeWindowTest` passes **unchanged** - all six of them,
`the_boxes_are_the_four_stems_with_only_bass_checked`, `no_port_at_start_says_so_and_starts_nothing`,
`the_checked_stems_are_transcribed_one_after_another`, `a_failed_transcription_keeps_what_arrived`,
`cancel_during_a_transcription_keeps_the_tracks_it_brought` and `a_deleted_clip_ends_the_chain`: those six are this
window's whole error handling, and the hidden check runs them by name. So does
`AudioToMidiProgressWindowTest`, `StemSplitProgressWindowTest`, `SidecarProgressWindowTest` and `TranscribeJobTest`.
"Audio to MIDI" on a single clip (WP-1033/WP-1068, `src/gui/AudioToMidiProgressWindow.cpp`) stays as it is: that job
gets **no** pitch range, its submit keeps carrying no `"opts"` key, and neither `setPitchRange` nor `stemPitchRange`
appears in that file.

### 6. `tests/src/core/SplitAndTranscribeWindowTest.cpp` - append exactly these two slots
Named **verbatim** like this (the check greps the names):

* `the_stem_pitch_ranges_are_as_stated()` - calls `SplitAndTranscribeWindow::stemPitchRange()` directly: bass gives
  `has_value()` with `first` 30.0 and `second` 400.0; vocals gives 75.0 and 1100.0; and `drums`, `other`, `keys`,
  `Bass`, `bass `, the empty string and `vocals2` all give no value.
* `each_stem_is_transcribed_with_its_own_pitch_range()` - the real chain against the file's `FakeSidecar` with all
  four boxes checked and everything answered: parse the body of each recorded request (`fake.request(2)`,
  `fake.request(4)`, `fake.request(6)`, `fake.request(8)` are the four submits), and assert that the bass submit's
  `params` has an `"opts"` object holding the numbers `min_hz` 30 and `max_hz` 400, the vocals submit's holds
  `min_hz` 75 and `max_hz` 1100, and that the drums and other submits carry no `"opts"` key at all - each on the
  request whose `audio_path` is that stem's file. Compare parsed JSON (`QJsonDocument::fromJson`, `toDouble()`),
  never the request text, for the two Qt-writing reasons stated above.

Both slots belong to this package: a slot that sets a range nowhere cannot show what the chain sent.

## Acceptance criteria (what the hidden check asserts, one line each)
1. `scope_only_allowed_files` - only the three files of section 1 changed; `submodules_untouched`;
   `scope_out_of_scope_paths_untouched` - the files listed there are unchanged;
   `additive_tests_src_core_SplitAndTranscribeWindowTest_cpp`, `additive_tests_CMakeLists_txt`,
   `additive_src_gui_CMakeLists_txt` - no existing line deleted or modified in those three.
2. `header_declares_stem_pitch_range` and `implementation_defines_stem_pitch_range` - the declaration and definition
   of section 2, with that exact spelling, in those two files (comments blanked before grepping, so a comment naming
   them satisfies nothing); `header_change_stays_small`, `implementation_change_stays_small`.
3. `pitch_range_set_before_the_job_starts` - inside `nextStep()`, `setPitchRange(` comes before `start(`.
4. `no_pitch_range_in_the_audio_to_midi_window` - neither `setPitchRange` nor `stemPitchRange` appears in
   `src/gui/AudioToMidiProgressWindow.cpp`.
5. `test_has_the_direct_slot`, `test_has_the_fake_sidecar_slot`, `the_new_slots_read_the_opts_keys`,
   `the_new_slots_read_recorded_requests` - the two slot names of section 6, and the new code reads `min_hz` out of a
   recorded `request(`.
6. `build_ok`, `build_warning_free`, `unit_tests_pass`, `SplitAndTranscribeWindowTest_pass`, `demo_render_ok` - no
   new compiler warning, every unit test in `tests/CMakeLists.txt` green, your own test green, a bundled demo still
   renders.
6b. `existing_slot_the_boxes_are_the_four_stems_with_only_bass_checked`,
   `existing_slot_no_port_at_start_says_so_and_starts_nothing`,
   `existing_slot_the_checked_stems_are_transcribed_one_after_another`,
   `existing_slot_a_failed_transcription_keeps_what_arrived`,
   `existing_slot_cancel_during_a_transcription_keeps_the_tracks_it_brought`,
   `existing_slot_a_deleted_clip_ends_the_chain` - each of the six pre-existing slots of your test is seen passing in
   the run log of the binary the check just built, by name.
7-18. twelve hidden probe slots in one QtTest binary against a fake sidecar on 127.0.0.1, each reading back the
   recorded body as parsed JSON: `stem_pitch_range_bass_is_30_to_400_hz`, `stem_pitch_range_vocals_is_75_to_1100_hz`,
   `stem_pitch_range_is_empty_for_drums_and_other`, `stem_pitch_range_is_empty_for_any_other_name` (empty string,
   `Bass`, `BASS`, `bass `, ` bass`, `bassline`, `vocals2`, `Vocals`, `drums `, `keys`, `residual`, `bass/drums`);
   `the_bass_job_is_asked_for_30_to_400_hz`, `the_vocals_job_is_asked_for_75_to_1100_hz`,
   `the_drums_job_sends_no_opts_key_at_all`, `the_other_job_sends_no_opts_key_at_all` (the four-stem chain, each
   submit matched to its own `audio_path`); `each_job_gets_the_range_of_its_own_stem` (only the last two boxes
   ticked: drums sends no `opts`, vocals sends 75/1100); `a_second_chain_asks_the_same_ranges_again` (the same window
   started twice: the second bass submit still carries 30/400);
   `the_ranges_change_nothing_else_of_the_chain` (no error text, the window hides, 10 requests, the clip muted, the
   same 8 tracks with the same names in the same order); `audio_to_midi_on_one_clip_still_sends_no_opts` (the single
   clip through `AudioToMidiProgressWindow::startAudioToMidi()`: its submit has `audio_path` and no `"opts"`, and the
   failure line still reads `job a1 cancelled` for a cancelled job).

## Real-run bar

Gate needs-run: the planner runs the built commit with the REAL sidecar (Demucs + Basic Pitch) through the menu
action "Split and transcribe" - only the `bass` box checked - on songs with a known bass line, taken from a NEW
hold-out set frozen by the planner in `agent-build-kit/loop-lmms/e2e/bars/WP-1084.HOLDOUT` before any scoring and
never seen by the drafter or the implementer. They are NOT the WP-1056 songs and are not the demos used while
tuning; each song is used at its own sample rate, never converted. PASS on every song of that hold-out set when:
(1) the number of notes on the bass note track whose pitch lies outside 30-400 Hz is 0;
(2) the bass note F-measure (a note matches a truth note when its onset is within +-50 ms and its pitch within
+-50 cents, at one global time shift) of the run WITH the range is greater than or equal to the F-measure of the same
song run WITHOUT it (the same commit, the `opts` left out of the submit), and the planner states the minimum gain per
song in whole percentage points when freezing the hold-out;
(3) the chain ends cleanly - the split's stem tracks added, the clip muted, exactly one note track named `bass`,
nothing else. The planner runs this; it is not the agent's job.

## Out of scope - do NOT touch
* `TranscribeJob`, `AiSidecarClient`, `StemSplitJob`, `StemSplitProgressWindow`, `SidecarProgressWindow`,
  `AudioToMidiProgressWindow`, `SampleClipView`, `StemBundle`: no change of any kind, and no new pitch-range API.
* Any range for "Audio to MIDI" on a single clip, for `drums` or for `other`; any range from the user (a dialog, a
  slider, a settings entry); per-song or measured ranges; note filtering after the transcription (dropping notes
  outside the band from the MIDI that came back) - the band is only ever ASKED for.
* Any other part of the window: naming, ordering, the boxes, the step texts, the error messages, Cancel, retrying a
  failed step, running steps in parallel, a progress bar, translations.
* No new file, no `CMakeLists.txt` line, no thread, no real sidecar started from LMMS code.

## Git
- Branch `wp-1084-split-transcribe-pitch-range` from the current HEAD (the integration base: do not switch to main first) at `d7c67770d2fe`.
- One commit, message: `WP-1084: per-stem pitch ranges for split-and-transcribe - bass 30-400 Hz, vocals 75-1100 Hz, drums and other unbounded`.
- Stage explicit paths only (never `git add -A`): the three source files of section 1 plus this task file
  (`TASKS/WP-1084-*.md`, handoff report filled). Those four paths and nothing else.
- **Do not push, do not merge, do not open a PR.**

---
## Handoff report - completed by the agent

Base `d7c67770d`, branch `wp-1084-split-transcribe-pitch-range`, one commit. Everything below was run by the
implementing agent in this worktree; the build dir was `/home/shubhankar_dgx/qwen-scratch/par/WP-1084-split-transcribe-pitch-range/build/lzb.vQLGUh`
(<worktree>/build/lzb.vQLGUh below), reused with `--out` for the rebuilds.

### What was written

* `include/SplitAndTranscribeWindow.h` (+7/-0): `<optional>` and `<utility>`, and the public static member
  `static std::optional<std::pair<double, double>> stemPitchRange( const QString& stem );` with its doc comment.
  No other member, no default, no overload, nothing stored.
* `src/gui/SplitAndTranscribeWindow.cpp` (+23/-0): the out-of-line definition - `bass` -> 30.0/400.0, `vocals` ->
  75.0/1100.0, everything else (`drums`, `other`, any other spelling) -> `std::nullopt`, compared with
  `stem == QLatin1String( "bass" )` so the comparison is exact, case and spaces included - and in `nextStep()`,
  directly after `auto job = new ai::TranscribeJob( ... )` and before `job->start()`:
  ```cpp
  if( const auto range = stemPitchRange( stem ) )
  {
      job->setPitchRange( range->first, range->second );
  }
  ```
* `tests/src/core/SplitAndTranscribeWindowTest.cpp` (+124/-0): the three `QJson*` includes and the two slots
  `the_stem_pitch_ranges_are_as_stated()` and `each_stem_is_transcribed_with_its_own_pitch_range()`, appended after
  the last existing slot. The second one parses the recorded request bodies (`QJsonDocument::fromJson` of the bytes
  after `\r\n\r\n`, `toDouble()`), never the text, and checks requests 2, 4, 6 and 8 - each first matched to its own
  `audio_path`.

### Scope (criterion 1)

```
$ git status --porcelain
 M include/SplitAndTranscribeWindow.h
 M src/gui/SplitAndTranscribeWindow.cpp
 M tests/src/core/SplitAndTranscribeWindowTest.cpp
?? TASKS/WP-1084-split-transcribe-pitch-range.md
$ git diff --numstat          # additions only: no line of any of the three was deleted or modified
7	0	include/SplitAndTranscribeWindow.h
23	0	src/gui/SplitAndTranscribeWindow.cpp
124	0	tests/src/core/SplitAndTranscribeWindowTest.cpp
```
`git diff --name-only` over all 17 paths of section 1 that must stay byte-for-byte (both progress windows,
`TranscribeJob.{h,cpp}`, `StemSplitJob.cpp`, `StemBundle.h`, `SampleClipView.cpp`, the three `CMakeLists.txt` and the
three other test files) prints nothing, and nothing in a submodule path is touched. `src/gui/CMakeLists.txt` and
`tests/CMakeLists.txt` are untouched at all, so they are trivially additive.

```
$ grep -c "setPitchRange\|stemPitchRange" src/gui/AudioToMidiProgressWindow.cpp
0
```

### Build and warnings (criteria 2, 6)

```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test
/home/shubhankar_dgx/qwen-scratch/par/WP-1084-split-transcribe-pitch-range/build/lzb.vQLGUh      # exit 0
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out <worktree>/build/lzb.vQLGUh
exit=0
$ grep -c "warning:" <builddir>/lz_build.log
0
$ grep -c "note:" <builddir>/lz_build.log
0
$ grep -n "Building CXX object.*SplitAndTranscribeWindow" <builddir>/lz_build.log
220:[ 13%] Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/SplitAndTranscribeWindow.cpp.o
422:[ 52%] Building CXX object tests/CMakeFiles/SplitAndTranscribeWindowTest.dir/src/core/SplitAndTranscribeWindowTest.cpp.o
```
The reported run is the last one: the three sources of this package were `touch`ed first, so the log really covers
both of its translation units (and `SplitAndTranscribeWindow.cpp` recompiles `mocs_compilation.cpp` too, since the
header changed). One thing found and fixed on the way: the first version returned
`std::make_pair( 30.0, 400.0 )`, and GCC 13 emitted a `-Wpsabi` *note* for that `std::pair<double, double>`
instantiation ("parameter passing ... changed to match C++14 in GCC 10.1", anchored at
`src/gui/SplitAndTranscribeWindow.cpp`). It is a note, not a `warning:`, but it is noise in this build's log, so the
two returns now construct the pair directly (`std::pair<double, double>( 30.0, 400.0 )`) and the log is clean of both
notes and warnings.

### Unit tests (criteria 6, 6b)

```
$ (cd <builddir>/tests && ctest --output-on-failure -j 8)
100% tests passed, 0 tests failed out of 55
Total Test time (real) =  23.99 sec
```
`SplitAndTranscribeWindowTest`, every slot by name - the six pre-existing ones unchanged, then the two new ones:
```
$ QT_QPA_PLATFORM=offscreen <builddir>/tests/SplitAndTranscribeWindowTest
PASS   : SplitAndTranscribeWindowTest::initTestCase()
PASS   : SplitAndTranscribeWindowTest::the_boxes_are_the_four_stems_with_only_bass_checked()
PASS   : SplitAndTranscribeWindowTest::no_port_at_start_says_so_and_starts_nothing()
PASS   : SplitAndTranscribeWindowTest::the_checked_stems_are_transcribed_one_after_another()
PASS   : SplitAndTranscribeWindowTest::a_failed_transcription_keeps_what_arrived()
PASS   : SplitAndTranscribeWindowTest::cancel_during_a_transcription_keeps_the_tracks_it_brought()
PASS   : SplitAndTranscribeWindowTest::a_deleted_clip_ends_the_chain()
PASS   : SplitAndTranscribeWindowTest::the_stem_pitch_ranges_are_as_stated()
PASS   : SplitAndTranscribeWindowTest::each_stem_is_transcribed_with_its_own_pitch_range()
PASS   : SplitAndTranscribeWindowTest::cleanupTestCase()
Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 21497ms
```
The neighbouring windows and the job that carries the range, in the same binary set:
```
TranscribeJobTest                Totals: 25 passed, 0 failed, ...  (incl. no_pitch_range_call_sends_no_opts_key,
                                                                 the_pitch_range_arrives_in_opts_as_given)
AudioToMidiProgressWindowTest    Totals: 9 passed, 0 failed, ...
StemSplitProgressWindowTest      Totals: 8 passed, 0 failed, ...
SidecarProgressWindowTest        Totals: 8 passed, 0 failed, ...
```
What the new chain slot actually asserts, so the reader can see the four bodies: all four boxes checked, the whole
chain against the file's `FakeSidecar`, then on the recorded requests - 10 requests in total (2 for the split, a
submit plus one status per stem), 8 new tracks (4 stem tracks + 4 note tracks), the clip muted, no error text, the
window hidden; request 2 `params.opts` = `min_hz` 30 / `max_hz` 400 on an `audio_path` ending `/bass.wav`, request 4
(drums) and request 6 (other) carry no `opts` key at all (`!params.contains("opts")`), request 8 (vocals) `min_hz` 75
/ `max_hz` 1100. The direct slot covers `bass`, `vocals`, and no value for `drums`, `other`, `keys`, `Bass`,
`"bass "`, the empty string and `vocals2`.

### Demo render (criterion 6)

```
$ QT_QPA_PLATFORM=offscreen <builddir>/lmms render data/projects/demos/Ashore.mmpz -f wav -o /tmp/wp1084_demo.wav
... PERFLOG |       Project Render | 9.12user, 12.07system 5.49elapsed
Loading project...
Done
$ ls -l /tmp/wp1084_demo.wav
-rw-rw-r-- 1 shubhankar_dgx shubhankar_dgx 22377560 Dec 14 02:01 /tmp/wp1084_demo.wav
```

### Not done here (as the task says)

The real-run gate (REAL Demucs + Basic Pitch through the menu action on the planner's `WP-1084.HOLDOUT` songs) is the
planner's, not the agent's: no real sidecar was started and nothing outside the unit tests touched one. No pitch range
was added anywhere for "Audio to MIDI" on a single clip, for `drums` or for `other`; no note filtering after the
transcription; `TranscribeJob` and the other classes of the out-of-scope list are untouched.
