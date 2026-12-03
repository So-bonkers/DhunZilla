---
id: WP-1045
title: TranscribeJob - set the transcriber's pitch range and send it as params.opts
phase: B
status: ready
depends_on: [WP-1005, WP-1032, WP-1043, WP-1044]
estimate_agent_hours: 1
human_review: none
touches: [include/TranscribeJob.h, src/core/TranscribeJob.cpp, tests/src/core/TranscribeJobTest.cpp]
---

## Context - why this exists

`TranscribeJob` (WP-1032, WP-1043, WP-1044, all on `main`) drives one
`{"backend": "basicpitch", "task": "transcribe"}` job of the AI sidecar: `start()` defers the submit, a timer polls
the job snapshot, and a `done` snapshot's `result.artifacts.midi` goes through `readMidiNotes()` and
`addNoteTrack()` into the song. So far the job sends exactly one parameter, and the transcriber therefore searches
for pitches over its own whole default band - which is why a transcription of a bass line comes back with the cymbals
in it. The caller (the menu action of a later package, and the "split then transcribe the bass" combo of the plan)
has to be able to say "look only between these two frequencies". This package is that switch, and nothing else: the
GUI that would use it, and any caller, are later packages.

This is package 4 of the accepted split of the old WP-1032 (packages 1-3 are WP-1032, WP-1043 and WP-1044, all
merged into the base of this task). The split keeps every package to one thing a caller can use: this one ends with
"the range I set is the range the sidecar was asked for".

Existing code to read first and reuse (do not reimplement, do not restructure):
- `include/TranscribeJob.h` and `src/core/TranscribeJob.cpp` as they are on `main`: `submit()` already builds the
  `params` object, `poll()` already handles the snapshots, and the `QPointer` guards of WP-1044 stay where they are.
- `include/AiSidecarClient.h` / `src/core/AiSidecarClient.cpp` (WP-1005): `submitJob(port, backend, task, params,
  &jobId, &error)` puts your `params` under the `"params"` key of the body verbatim - you never touch the body
  yourself, and you do not change the client.
- the `FakeSidecar`, `pumpUntil`, `pumpEventsFor`, `sentBody()` and `doneSnapshot()` helpers already in
  `tests/src/core/TranscribeJobTest.cpp`. `sentBody(fake.request(0))` is how a test reads back the JSON the submit
  really sent over the socket - use that, do not build the expected string yourself.

Measured on this base (`80d3b91b7d57`), with the reference of this task, so you know what you are aiming at. The body
of the submit with no range set is
```
{"backend":"basicpitch","params":{"audio_path":"./sub dir/../song.wav"},"task":"transcribe"}
```
and with `setPitchRange(41.25, 7999.5)`:
```
{"backend":"basicpitch","params":{"audio_path":"./sub dir/../song.wav","opts":{"max_hz":7999.5,"min_hz":41.25}},"task":"transcribe"}
```
Two facts about Qt's JSON writer that the acceptance probes are written around (`QJsonObject` in Qt 5.15.13): the
keys come out **sorted**, so `"max_hz"` is written before `"min_hz"` and `"opts"` after `"audio_path"` - you do not
have to, and must not try, to force an order; and a double with no fractional part is written without a decimal
point, so `440.0` becomes `440` and `0.0` becomes `0` while `41.25` stays `41.25`. Every probe therefore **parses**
the recorded body and compares the numbers, never the text.

Pitfalls on this base (measured):
- Raw string literals (`R"(...)"`) inside a QtTest class body break moc 5.15 - write the JSON fixtures as ordinary
  escaped strings, like the existing slots of that file do.
- `QCOMPARE` / `QVERIFY` expand to a bare `return;`, so they do not compile inside a helper function that returns a
  value. Keep the assertions in the slots, or make the helper `void`.
- `QJsonObject::keys()` returns the keys sorted alphabetically; `QStringList({"audio_path", "opts"})` compares equal
  to it.
- Do not name a local `progress` in `poll()` (it collides with the signal), and keep the file's tab indentation and
  the two nested `namespace lmms {` / `namespace ai {` blocks.

## Spec - normative (this task file is the contract)

### Files (these 3 source files, plus the task file; stage no others)
The hidden check's `scope_only` rule allows exactly `include/TranscribeJob.h`, `src/core/TranscribeJob.cpp` and
`tests/src/core/TranscribeJobTest.cpp` (plus this task file). `submodules_untouched`, and
`scope_out_of_scope_paths_untouched` requires these to be **unchanged**: `include/AiSidecarClient.h`,
`src/core/AiSidecarClient.cpp`, `include/NoteImport.h`, `src/core/NoteImport.cpp`, `include/MidiFileReader.h`,
`src/core/MidiFileReader.cpp`, `include/StemSplitJob.h`, `src/core/StemSplitJob.cpp`, `include/Song.h`,
`src/core/Song.cpp`, `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`, `src/core/main.cpp`,
`tests/src/core/StemSplitJobTest.cpp` and `tests/src/core/AiSidecarClientTest.cpp`. No new file, and no line added to
any `CMakeLists.txt` - you are adding members to two existing files and slots to an existing test.
`tests/src/core/TranscribeJobTest.cpp` is checked with `additive`: **not one existing line may be deleted or
modified** - append your new slots after the last one.
The two source files must stay a small addition, not a rewrite: `implementation_change_stays_small` allows 6 to 60
added and at most 8 deleted lines in `src/core/TranscribeJob.cpp`; `header_change_stays_small` allows 3 to 60 added
and at most 8 deleted lines in `include/TranscribeJob.h` (its doc comment may be adjusted - that is the only reason
a deleted line is tolerated there).

### 1. The interface, in `include/TranscribeJob.h`
Add exactly these two public members to `lmms::ai::TranscribeJob`, spelled like this (the check greps the
declarations in the header and the definitions in the implementation):

```cpp
	void setPitchRange(double minHz, double maxHz);
	bool hasPitchRange() const;
```

`setPitchRange()` returns nothing and cannot fail. `hasPitchRange()` is `const`. Both are defined **out of line**, in
`src/core/TranscribeJob.cpp`, as `TranscribeJob::setPitchRange` and `TranscribeJob::hasPitchRange`, like every other
member of this class. No other public member is added: no getter for the two bounds (the contract observes them
through the submit body), no setter for one bound at a time, no "clear the range" call, no constructor parameter.
Store them in private members of your own naming - the check never looks at member names.

### 2. `hasPitchRange()` - false until a call, true from then on, per object
Before the first `setPitchRange()` call on an object, `hasPitchRange()` is false. After any call it is true - for
**any** two `double` values, including `0.0, 0.0`, equal bounds, reversed bounds and a negative bound. A second call
leaves it true. It is per object: a job that was never given a range reports false even while another job of the same
program has one. None of this sends or arms anything: constructing jobs and calling `setPitchRange()` without
`start()` leaves the sidecar at zero requests.

### 3. With no call, the submit body does not change at all
Without a `setPitchRange()` call on this object, `"params"` is exactly `{"audio_path": <the path as the constructor
got it>}` - **no `"opts"` key at all**, not an empty one, not one with zeros in it: the key is absent, and the sidecar
keeps its own range. `"audio_path"` is still the path unchanged (a relative one stays relative - WP-1032's rule,
unchanged here), and the body keeps its three keys `backend`, `params`, `task`.

### 4. With a call, the range goes into `params.opts` as exactly two numbers
With a `setPitchRange(minHz, maxHz)` call, the submit's `"params"` object has **exactly two keys**, `audio_path` and
`opts`. `"opts"` is a JSON **object** with exactly the two keys `"min_hz"` and `"max_hz"` - those are the key names,
verbatim, and they must appear as string literals in your implementation (the check greps `"opts"`, `"min_hz"` and
`"max_hz"` in `src/core/TranscribeJob.cpp` with the comments blanked). Each of the two is a JSON **number** whose
value is the `double` that call was given; `"opts"` carries nothing else, and no other key appears in `"params"`.

The two bounds are nested under `"opts"`, and **only** there: no `"min_hz"` or `"max_hz"` key directly in `"params"`,
and none at the top level of the body next to `backend`, `task` and `params`. A flat `{"audio_path": ..., "min_hz":
...}` is wrong, and so is `{"audio_path": ..., "min_hz": ..., "opts": {...}}`.

### 5. The numbers are sent exactly as they were given - nothing here decides music
`setPitchRange()` stores and `submit()` sends: no clamping, no rounding, no unit conversion, no `int` cast, no
sorting, no swapping, no validating, and nothing is ever refused or reported. In particular:
- `setPitchRange(0.0, 0.0)` really does send `"min_hz": 0` and `"max_hz": 0` - **0 does not mean "no range"**; only
  the absence of a call means that (rule 3).
- `setPitchRange(7999.5, 41.25)` - a min above the max - is sent as min 7999.5 and max 41.25. Do not sort the pair
  and do not swap it back: whether that pair makes musical sense is the transcriber's question, not this class's.
- `setPitchRange(440.0, 440.0)` - equal bounds - is sent as two equal numbers.
- `setPitchRange(-5.25, 0.0)` is sent as -5.25 and 0.
- a fraction and a whole number keep their digits: `setPitchRange(0.0625, 20000.0)` sends 0.0625 and 20000. The
  bounds are JSON numbers, never strings, and `0.0625` must not become `0`.
No message, signal or state of the job changes because of a range: a range is only ever *sent*.

### 6. Several calls: the last one before the submit wins; the bounds are read at the submit
Every call replaces the pair stored by the previous one, and the pair that goes into the body is the one stored **when
the submit is built** - in `submit()`, not at the moment of the call. So:
- `setPitchRange(50.0, 6000.0)` followed by `setPitchRange(100.5, 200.25)` before `start()` sends 100.5 and 200.25,
  and neither number of the earlier call appears anywhere in the body;
- `start()` only arms the deferred submit, so a `setPitchRange()` that comes after `start()` but before the event loop
  gets to the submit still counts and is the pair that is sent;
- every `TranscribeJob` object carries its own pair - two jobs of one program send their own ranges, and neither one's
  range leaks into the other.

### 7. After the job is over, a range changes nothing
`setPitchRange()` may be called at any time, including after `finished()` or `failed()`. `hasPitchRange()` then
reports true, and nothing else happens: no second submit (WP-1032's one-job-per-object rule), no further request, no
second signal, nothing added to the song. A range that arrives after the body was built belongs to no request.

### 8. Everything else stays exactly as it is
The submit's `backend` `basicpitch`, `task` `transcribe` and `audio_path` rules, one `POST /jobs` then one
`GET /jobs/<id>` per poll (one request at a time), the poll interval and the timeout rule, the `state` handling and
every message string (`job <id> failed: <message>`, `job <id> failed`, `no result for job <id>`,
`no MIDI file for job <id>`, `artifacts.midi must be an absolute path: <path>`, `job <id> cancelled`,
`sidecar job timed out after <n> ms`), the `progress` percent arithmetic, the `done` branch order (read the MIDI
file, then the zero-note short circuit, then the name, then `addNoteTrack()`, then `finishWith()`), the track name
and the `transcription` fallback, the WP-1044 `QPointer` guards, `running()`, and `finished(int tracks)`: all
unchanged. A job that carries a range must still add exactly one note track and one mixer channel, still report its
progress and end with exactly one signal. Out of scope and checked: `jobResult(`, `launchSidecar(` and `QProcess` do
not appear in `src/core/TranscribeJob.cpp`, and `QWidget`, `QApplication`, `QMessageBox` and `MainWindow.h` do not
appear in `include/TranscribeJob.h`.

### 9. `tests/src/core/TranscribeJobTest.cpp` - append exactly these four slots
Named **verbatim** like this (the check greps the names, then requires the three slots that set a range to call
`setPitchRange`, requires `no_pitch_range_call_sends_no_opts_key()` to call it **not at all** - a slot that sets a
range cannot show that an unset range sends nothing - and requires every one of the four to ask `hasPitchRange()`
where relevant, to read a recorded request (`sentBody` or `.request(`) and to look at an `opts` key):

* `no_pitch_range_call_sends_no_opts_key()` - `hasPitchRange()` is false before `start()`, and the submit's
  `"params"` is exactly `{"audio_path": ...}` with no `"opts"` key in it.
* `the_pitch_range_arrives_in_opts_as_given()` - one `setPitchRange(41.25, 7999.5)` before `start()`: `"params"` has
  exactly `audio_path` and `opts`, `"opts"` has exactly `min_hz` and `max_hz` as numbers with exactly those two
  values, and the audio path is still the path as given.
* `the_last_pitch_range_call_before_the_submit_wins()` - two calls before `start()` (the second one wins), and a
  second job whose `setPitchRange()` comes after its `start()` and before the event loop runs: that pair is the one
  sent.
* `any_two_numbers_are_sent_as_given()` - `0.0, 0.0`; `7999.5, 41.25`; `-5.25, 0.0`; `440.0, 440.0`; `0.0625,
  20000.0`: every pair reaches the sidecar unchanged, one job each, `hasPitchRange()` true in every case.

Read the body back with the file's existing `sentBody(fake.request(<n>))` and compare parsed JSON (`keys()`,
`toDouble()`, `isDouble()`), never the request text - Qt writes the keys sorted and `440.0` as `440`, and the hidden
probes do the same. End each of these jobs with a terminal snapshot (`{"state":"cancelled"}` is what the reference
uses) so nothing lingers, and give every job a short `setPollInterval(20)`.

## Acceptance criteria (what the hidden check asserts, one line each)
1. `scope_only_allowed_files` - only the three files above changed; `submodules_untouched`;
   `scope_out_of_scope_paths_untouched` - the files listed under Files are unchanged;
   `additive_tests_src_core_TranscribeJobTest_cpp` - no existing test line deleted or modified.
2. `header_declares_setPitchRange` and `header_declares_hasPitchRange` - the two declarations of section 1, with
   those exact parameter names, in `include/TranscribeJob.h`; `implementation_defines_setPitchRange` and
   `implementation_defines_hasPitchRange` - both defined in `src/core/TranscribeJob.cpp`.
3. `implementation_names_the_opts_key`, `implementation_names_the_min_hz_key`,
   `implementation_names_the_max_hz_key` - the JSON key literals `"opts"`, `"min_hz"` and `"max_hz"` appear in
   `src/core/TranscribeJob.cpp` (comments blanked first, so a comment naming them satisfies nothing).
4. `no_job_result_call`, `no_launch_sidecar_call`, `no_qprocess` - `jobResult(`, `launchSidecar(` and `QProcess`
   absent from the implementation; `no_widget_in_the_header` - `QWidget`, `QApplication`, `QMessageBox`,
   `MainWindow.h` absent from the header.
5. `implementation_change_stays_small` (6-60 added, at most 8 deleted lines in the `.cpp`) and
   `header_change_stays_small` (3-60 added, at most 8 deleted in the header).
6. `test_has_the_four_new_slots` - the four slot names of section 9; `new_slots_look_at_the_submit_body` - the three
   range slots call `setPitchRange`, `no_pitch_range_call_sends_no_opts_key` calls it nowhere and asks
   `hasPitchRange()`, and all four read a recorded request and look at an `opts` key;
   `test_needs_the_new_api` - your test file no longer compiles against the base's `TranscribeJob.h` and
   `TranscribeJob.cpp`, i.e. the new slots really exercise the new API.
7. `build_ok`, `build_warning_free`, `unit_tests_pass`, `TranscribeJobTest_pass`, `demo_render_ok` - the standard
   gates: no new compiler warning, every unit test in `tests/CMakeLists.txt` green, a bundled demo still renders.
8-20. thirteen hidden probe slots, run as one QtTest binary against a fake sidecar on 127.0.0.1 that records every
   request, each reading back the recorded body as parsed JSON: `has_pitch_range_before_and_after_the_call` (rule 2,
   including two jobs and a repeat call, and zero requests sent by that slot);
   `no_call_sends_no_opts_key_at_all` (rule 3, and the body's three keys);
   `the_range_arrives_under_params_opts_as_two_numbers` (rule 4: 41.25 / 7999.5 as exactly two numbers);
   `nothing_range_shaped_lands_flat` (rule 4's nesting: no `min_hz` / `max_hz` in `params` or at the top level, both
   numbers really in the nested object); `the_last_call_before_the_submit_wins` (rule 6, three calls, and none of the
   earlier pairs anywhere in the body); `a_call_after_start_counts_while_the_submit_has_not_run` (rule 6, the submit
   provably not sent when the call lands); `two_job_objects_send_their_own_range` (rule 6, two objects);
   `reversed_and_equal_bounds_are_sent_as_given` (rule 5: 7999.5 / 41.25 and 440.0 / 440.0);
   `zero_and_negative_bounds_are_sent_as_given` (rule 5: `0.0, 0.0` and `-5.25, 0.0` really do send an `"opts"`
   object); `a_fraction_and_a_whole_number_keep_their_value` (rule 5: `0.0625, 20000.0`, both still JSON numbers);
   `a_range_changes_nothing_else_about_a_live_job` (rule 8 with a range set: 4 requests, 2 progress signals,
   `finished(1)`, one new track and one new mixer channel, `"audio_path"` still the relative path as given);
   `a_range_changes_none_of_the_failure_messages` (rule 8: with a range set the job still reports
   `job j7 failed: gpu busy`, `no result for job j7` and
   `artifacts.midi must be an absolute path: out/midi/song.mid`, two requests each, nothing added);
   `a_range_set_after_the_job_is_over_changes_nothing` (rule 7: after `finished(1)`, a new range plus `start()` sends
   no further request and adds nothing).

## Out of scope
* No pitch-range getters or setters besides the two of section 1, no range in the constructor, no way to take a range
  away again, no validation, no default range in LMMS: with no call, no `"opts"` key.
* No GUI: no widget, dialog, job panel or right-click action that would set a range, no `src/gui/` file, no
  `MainWindow`.
* Nothing about what the sidecar does with `min_hz` / `max_hz`: this package only sends them. No real sidecar is
  started, no `launchSidecar(`, no `QProcess`, no second sidecar call (`jobResult(` stays out).
* The notes, the track name, the tempo, the state machine, the messages, the timeout and the lifetime guards are
  WP-1032 / WP-1043 / WP-1044 rules and stay as they are; this package adds neither a new state nor a new message.
* Cancelling, retrying, resuming or starting a second job on one object; any thread; CLI changes; any change to
  `AiSidecarClient`, `MidiFileReader`, `NoteImport`, `StemSplitJob`, `Song` or a `CMakeLists.txt`.

## Git
* Branch `wp-1045-transcribejob-set-transcriber-s` from the current HEAD (the integration base: do not switch to main first) at `80d3b91b7d57`.
* One commit, message `WP-1045: TranscribeJob - set the transcriber's pitch range and send it as params.opts`.
* Stage explicit paths only (never `git add -A`): the three source files above **plus this task file**
  (`TASKS/WP-1045-*.md`, with the handoff report filled in). Those four paths and nothing else - the scope rule
  rejects any other.
* **Do not push, do not merge, do not open a PR.**

## Handoff report - completed by the agent

### What was changed (exactly the three allowed source files)

* `include/TranscribeJob.h` (+27 / -2): the two public members of section 1, declared
  `void setPitchRange(double minHz, double maxHz);` and `bool hasPitchRange() const;`, the
  three private members `m_minHz`, `m_maxHz`, `m_hasPitchRange`, and two doc-comment touch
  ups (the two deleted lines are both doc lines: `\param audioFile ... the job's only
  parameter` -> `the job's parameter`, and one sentence added at the end of the submit
  paragraph). No other public member, no constructor parameter.
* `src/core/TranscribeJob.cpp` (+35 / -0): both members defined out of line as
  `TranscribeJob::setPitchRange` and `TranscribeJob::hasPitchRange`; the three members
  initialised in the constructor's initializer list; `submit()` adds, only when
  `m_hasPitchRange`, a `QJsonObject opts` with `insert("min_hz", m_minHz)`,
  `insert("max_hz", m_maxHz)` and `params.insert("opts", opts)`. Nothing else in the file
  moved: `start()`, `poll()`, the messages, the percent arithmetic, the `QPointer` guards and
  the done-branch order are byte for byte what they were.
* `tests/src/core/TranscribeJobTest.cpp` (+275 / -0): the four slots of section 9 appended
  after the last existing one. Not one existing line deleted or modified, no CMakeLists line.

`git diff --numstat`:
```
27	2	include/TranscribeJob.h
35	0	src/core/TranscribeJob.cpp
275	0	tests/src/core/TranscribeJobTest.cpp
```
`git diff --name-only` - only those three paths; the files listed under Files (AiSidecarClient,
NoteImport, MidiFileReader, StemSplitJob, Song, the CMakeLists files, main.cpp, the two other
test files) and every submodule directory are untouched (`git status --porcelain` shows only
these three plus this task file).

### Build and unit tests

```
export QT_QPA_PLATFORM=offscreen
B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
echo $?
0
echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1045-transcribejob-set-transcriber-s/build/lzb.BwKneH
```
(build + ctest exit 0; the log is `$B/lz_build.log`)

Compiler warnings in the whole build log - `grep -c "warning:" "$B/lz_build.log"`:
```
0
```
(`grep -i "error:"` is 0 as well. The only `Warning:` lines in the log are the two pre-existing
`lrelease` locale notices for `data/locale/bs.qm` and `data/locale/sr.qm`, not compiler output.)

ctest - `100% tests passed, 0 tests failed out of 39`, the job's own line:
```
39/39 Test #38: TranscribeJobTest ................   Passed   19.61 sec

100% tests passed, 0 tests failed out of 39
Total Test time (real) =  24.17 sec
```

`$B/tests/TranscribeJobTest` on its own, every slot of the file:
```
Totals: 25 passed, 0 failed, 0 skipped, 0 blacklisted, 19700ms
```

### The four new slots, and what really went over the socket

`$B/tests/TranscribeJobTest no_pitch_range_call_sends_no_opts_key
the_pitch_range_arrives_in_opts_as_given the_last_pitch_range_call_before_the_submit_wins
any_two_numbers_are_sent_as_given` - every body below is the recorded request read back with
the file's own `sentBody(fake.request(0))`:
```
QDEBUG : no_pitch_range_call_sends_no_opts_key() no pitch range was asked for, the submit body was: {"backend":"basicpitch","params":{"audio_path":"./sub dir/../song.wav"},"task":"transcribe"}
PASS   : TranscribeJobTest::no_pitch_range_call_sends_no_opts_key()
QDEBUG : the_pitch_range_arrives_in_opts_as_given() the range 41.25..7999.5 arrived under params.opts as: {"max_hz":7999.5,"min_hz":41.25}
PASS   : TranscribeJobTest::the_pitch_range_arrives_in_opts_as_given()
QDEBUG : the_last_pitch_range_call_before_the_submit_wins() two calls, the body of the first job was: {"backend":"basicpitch","params":{"audio_path":"first take.wav","opts":{"max_hz":200.25,"min_hz":100.5}},"task":"transcribe"}
QDEBUG : the_last_pitch_range_call_before_the_submit_wins() a range set after start() sent the body: {"backend":"basicpitch","params":{"audio_path":"second take.wav","opts":{"max_hz":2000.75,"min_hz":1000.25}},"task":"transcribe"}
PASS   : TranscribeJobTest::the_last_pitch_range_call_before_the_submit_wins()
QDEBUG : any_two_numbers_are_sent_as_given() the pair 0 / 0 reached the sidecar as: {"backend":"basicpitch","params":{"audio_path":"song.wav","opts":{"max_hz":0,"min_hz":0}},"task":"transcribe"}
QDEBUG : any_two_numbers_are_sent_as_given() the pair 7999.5 / 41.25 reached the sidecar as: {"backend":"basicpitch","params":{"audio_path":"song.wav","opts":{"max_hz":41.25,"min_hz":7999.5}},"task":"transcribe"}
QDEBUG : any_two_numbers_are_sent_as_given() the pair -5.25 / 0 reached the sidecar as: {"backend":"basicpitch","params":{"audio_path":"song.wav","opts":{"max_hz":0,"min_hz":-5.25}},"task":"transcribe"}
QDEBUG : any_two_numbers_are_sent_as_given() the pair 440 / 440 reached the sidecar as: {"backend":"basicpitch","params":{"audio_path":"song.wav","opts":{"max_hz":440,"min_hz":440}},"task":"transcribe"}
QDEBUG : any_two_numbers_are_sent_as_given() the pair 0.0625 / 20000 reached the sidecar as: {"backend":"basicpitch","params":{"audio_path":"song.wav","opts":{"max_hz":20000,"min_hz":0.0625}},"task":"transcribe"}
PASS   : TranscribeJobTest::any_two_numbers_are_sent_as_given()
```
The no-call body is exactly the base's body measured in the Context section, so nothing changed
without a call; the range body is the reference's shape, with Qt's own key order (`max_hz`
before `min_hz`, `opts` after `audio_path`) and `20000.0` written as `20000` - the slots compare
parsed JSON (`keys()`, `isDouble()`, `toDouble()`), never the text, and each job ends with a
`{"state":"cancelled"}` snapshot at `setPollInterval(20)`. `0.0, 0.0` really does send an
`"opts"` object, `7999.5, 41.25` is not sorted or swapped, and `0.0625` stays `0.0625`.
`the_last_pitch_range_call_before_the_submit_wins()` additionally shows the submit had not run
yet when the second job's call landed (`QCOMPARE(fake.requestCount(), 2)` right after `start()`),
that the earlier pair is nowhere in the first body (`!contains("\"min_hz\":50")` and
`!contains("\"max_hz\":6000")`), and that two objects send their own ranges.

### The static rules, checked with the same greps the check uses

```
$ grep -n -e 'jobResult(' -e 'launchSidecar(' -e 'QProcess' src/core/TranscribeJob.cpp | wc -l
0
$ grep -n -e 'QWidget' -e 'QApplication' -e 'QMessageBox' -e 'MainWindow.h' include/TranscribeJob.h | wc -l
0
$ grep -n -e '"opts"' -e '"min_hz"' -e '"max_hz"' src/core/TranscribeJob.cpp
157:	// A pitch range the caller set goes under "opts" as exactly the two numbers
158:	// "min_hz" and "max_hz" it was given, and nothing else; with no call there
159:	// is no "opts" key at all, not an empty one, so the sidecar keeps its own
166:		opts.insert("min_hz", m_minHz);
167:		opts.insert("max_hz", m_maxHz);
168:		params.insert("opts", opts);
$ grep -n -e 'void setPitchRange(double minHz, double maxHz);' -e 'bool hasPitchRange() const;' include/TranscribeJob.h
111:	void setPitchRange(double minHz, double maxHz);
114:	bool hasPitchRange() const;
$ grep -n -e 'TranscribeJob::setPitchRange' -e 'TranscribeJob::hasPitchRange' src/core/TranscribeJob.cpp
106:void TranscribeJob::setPitchRange(double minHz, double maxHz)
118:bool TranscribeJob::hasPitchRange() const
$ grep -n -e 'void no_pitch_range_call_sends_no_opts_key()' -e 'void the_pitch_range_arrives_in_opts_as_given()' \
      -e 'void the_last_pitch_range_call_before_the_submit_wins()' -e 'void any_two_numbers_are_sent_as_given()' \
      tests/src/core/TranscribeJobTest.cpp
2040:	void no_pitch_range_call_sends_no_opts_key()
2094:	void the_pitch_range_arrives_in_opts_as_given()
2157:	void the_last_pitch_range_call_before_the_submit_wins()
2246:	void any_two_numbers_are_sent_as_given()
```
The key literals are in real code (lines 166-168), not only in the comment, and
`no_pitch_range_call_sends_no_opts_key()` contains the string `setPitchRange` nowhere at all -
`awk` over that slot's body gives 0 - while it does ask `hasPitchRange()` three times, reads
`sentBody(fake.request(0))` and looks at `"opts"` (`params.contains("opts")`).
`git show HEAD:include/TranscribeJob.h | grep -c 'PitchRange'` is `0`, so the new test file
cannot compile against the base's header and implementation.

### Demo render (rule `demo_render_ok`)

```
$ "$B/lmms" render data/projects/demos/TobyDox-Psycho.mmpz -f wav -o "$B/demo_render.wav"
...
|-----------------------------------------------   |  93% |  PERFLOG |       Project Render | 7.57user, 12.23system 2.81elapsed
Loading project...
Done
RENDER_EXIT=0
-rw-rw-r-- 1 shubhankar_dgx shubhankar_dgx 31045720 .../build/lzb.BwKneH/demo_render.wav
```
(The `Sample not found: empty.wav` and `Unknown LADSPA plugin fastLookaheadLimiter` lines are
this demo's pre-existing load messages, unchanged by this package; the render itself is a real
31 MB wav.)

### Out of scope / PROPOSE

Nothing outside the three files was touched, and nothing outside this package needs to change -
no `PROPOSE:` note.

### Git

Branch `wp-1045-transcribejob-set-transcriber-s` from the integration HEAD `80d3b91b7d57`, one
commit `WP-1045: TranscribeJob - set the transcriber's pitch range and send it as params.opts`,
staging the four explicit paths (the three source files plus this task file). Not pushed, not
merged, no PR.
