---
id: WP-1026
title: StemSplitJob speaks the real sidecar protocol - audio_path in, stems_file back, relative bundle paths refused
phase: B
status: ready
depends_on: []
estimate_agent_hours: 0.75
human_review: none
touches: [include/StemSplitJob.h, src/core/StemSplitJob.cpp, tests/src/core/StemSplitJobTest.cpp]
---

## Context - why this exists

`StemSplitJob` (WP-1011, lifetime fixed by WP-1025) has never talked to the real sidecar. Its own tests used a
fake sidecar that was written from the same wrong field names, so they agreed with the code and both were wrong.
Verified against the real sidecar on 2026-11-30, three defects:

1. **The submit is refused.** The job sends `params.input`; the sidecar wants `params.audio_path`, and every job
   dies at submission with `task 'separate' requires params.audio_path (string), got None`.
2. **A finished job finds no bundle.** A done `separate` job answers with `result.stems_file`; the job reads
   `result.stems_json`, so a job that worked ends with `no stems.json for job <id>` and adds nothing.
3. **A relative bundle path is silently resolved.** A sidecar started with a *relative* `--jobs-dir` answers with
   relative paths. `loadStemBundle()` opens the path it is given, and a relative one is resolved against the
   current working directory of the lmms process. Measured on `57647037d118` with the CWD set to a directory
   holding a real `stems.json`: the job reported `finished(2)` and added **two sample tracks from a bundle that
   has nothing to do with the job** - no error at all. A path this process cannot locate has to be an error, not
   a guess.

The real snapshots (exactly as the sidecar answers, from the 2026-11-30 run):

```
done:   {"job_id":"66ec01aa7dfd","backend":"mocksep","task":"separate","state":"done","progress":1.0,
         "result":{"artifacts":{"vocals":"/j/vocals.wav","drums":"/j/drums.wav","bass":"/j/bass.wav",
                   "other":"/j/other.wav"},"raw_dir":null,"provenance_file":"/j/provenance.json",
                   "stems_file":"/j/stems.json"}}
failed: {"state":"failed","progress":null,
         "error":{"code":"bad_request","message":"task 'separate' requires params.audio_path (string), got None",
                  "retryable":false}}
```

Existing code to read first and reuse (do not reimplement): `src/core/StemSplitJob.cpp` (`submit()`, `poll()`),
`include/AiSidecarClient.h` (`submitJob()`, `jobStatus()` - unchanged here), `include/StemBundle.h`
(`loadStemBundle()` - unchanged here, including its `cannot read <path>` message), and the `FakeSidecar` +
`pumpUntil` + `doneSnapshot` helpers already in `tests/src/core/StemSplitJobTest.cpp` - your new test slot uses
exactly those.

## Spec - normative (this task file is the contract)

### Files (these 3 source files, plus the task file; stage no others)
`include/StemSplitJob.h` (doc comment only - its **code** must stay identical), `src/core/StemSplitJob.cpp`,
`tests/src/core/StemSplitJobTest.cpp`. `include/AiSidecarClient.h`, `src/core/AiSidecarClient.cpp`,
`include/StemBundle.h`, `src/core/StemBundle.cpp`, `src/core/CMakeLists.txt` and `tests/CMakeLists.txt` are
**unchanged**: no new source file, no new test file, no changed line in either CMake list.

### 1. `submit()`: the one parameter is `audio_path`
The params object of the submit gets exactly one key, named **`audio_path`**, holding the constructor's
`audioFile` exactly as it was given - a relative path stays relative, nothing is cleaned, made absolute or
resolved. The old key `input` is gone: the string `"input"` must not appear anywhere in
`src/core/StemSplitJob.cpp` afterwards, and there is no fallback that sends both. Everything else about the
request stays: `POST /jobs`, `{"backend": "demucs", "task": "separate", "params": {...}}`.

### 2. `poll()`, `done` branch: the bundle is `result.stems_file`
Take `stems_file` out of the snapshot's `result` object. The old name `stems_json` is gone completely - the
string `stems_json` must not appear anywhere in `src/core/StemSplitJob.cpp` afterwards, and a result that carries
only `stems_json` is treated as a result **without** a bundle, even when that file exists and would load.

### 3. A relative `stems_file` ends the job, naming it
The value of `stems_file` is handed to `loadStemBundle()` only if it is an absolute path - `QDir::isAbsolutePath()`,
which on this platform means it begins with `/`. Anything else ends the job with exactly one `failed()` message:

```
stems_file must be an absolute path: <the value exactly as the sidecar sent it>
```

That message is said by `StemSplitJob` itself, before `loadStemBundle()` is ever called, so nothing of the path is
resolved against the current directory. This rule applies to the **answer** only: the `audio_path` you send in
section 1 keeps its own rule and stays exactly as the constructor got it.

### 4. The order inside the `done` branch, and the messages
In this order, one `failed()` and no stem track for the first rule that applies:

1. no `result` object (or one that is not an object) - `no result for job <job id>`
2. `stems_file` missing, empty (`""`), null or not a string - `no stems.json for job <job id>`
3. `stems_file` present and non-empty but not absolute - `stems_file must be an absolute path: <value>`
4. otherwise `loadStemBundle(<stems_file, as given>, &e)` - its message, unchanged, e.g.
   `cannot read /no/such/dir/stems.json`

An empty `stems_file` is therefore case 2, **not** case 3. Nothing else about `poll()` changes: the state string
still decides (`running` with a full `result` object is not a success - it only reports its progress), the
`failed` / `cancelled` handling and their messages (`job %1 failed: %2`, `job %1 cancelled`), the timeout
message, the percent arithmetic and the request count (one `POST`, then one `GET /jobs/<id>` per poll) all stay
as they are.

### 5. Everything else in the job stays exactly as it is
The interface in `include/StemSplitJob.h` - constructor, both setters, `start()`, `running()`, the three signals,
the members - is unchanged: with the comments blanked, the header's code must be identical to the base. In
`src/core/StemSplitJob.cpp`, WP-1025's lifetime guards stay: the `QPointer<StemSplitJob>` guard of `this` around
both blocking calls, and the job id still arriving through a local (the string `&m_jobId` must not appear). Keep
the whole change inside `submit()` and `poll()` plus their comments: the reference is 18 added and 5 deleted
lines in that file, and the check accepts at most 45 added and 25 deleted lines - comments included.

### 6. `include/StemSplitJob.h` - the doc comment says what the code now does
The class doc comment describes the interface this task changes, so it must name the new field, `"audio_path"`,
in `\param audioFile` and in the `start()` paragraph, name `stems_file` as the result field, and say in one
sentence that a `stems_file` which is not an absolute path ends the job naming it - a sidecar run with a relative
`--jobs-dir` answers with relative paths, and this class does not guess which directory they are relative to. No
other file's comments are touched. (The hidden check never reads comments - every source probe blanks them first -
so this deliverable is read by the reviewer, not by the script.)

### 7. `tests/src/core/StemSplitJobTest.cpp` - update the fixtures, add one slot
* Every existing fixture that named the old fields now names the new ones: the submit assertions check the one
  parameter `audio_path`, and `doneSnapshot()` answers with the real shape of the snapshot above (a
  `stems_file` key; the old string `"input"` must not be left anywhere in the file).
* Keep every existing slot with its name. The check greps for all of them:
  `submit_posts_the_separate_job`, `progress_percent_from_the_snapshot`, `failed_job_reports_the_sidecar_message`,
  `tracks_are_added_and_nothing_existing_changes`, `empty_stem_list_adds_nothing`,
  `one_request_at_a_time_and_a_late_answer_still_counts`, `poll_interval_is_the_timer_of_the_next_re_arm`,
  `job_deadline_ends_the_job_before_the_next_request`, `start_without_an_event_loop_still_submits_once`,
  `the_job_destroyed_during_the_submit_wait_sends_nothing_more`,
  `the_job_destroyed_during_a_status_wait_adds_no_tracks`, `a_slot_of_progress_may_destroy_the_job` - and one new
  one. (`stems_json_that_cannot_be_read_adds_nothing` is the one slot whose name changes with the field it tests:
  call it `stems_file_that_cannot_be_read_adds_nothing`.)
* Add exactly one new slot, named **verbatim** `a_relative_stems_file_names_it_and_adds_nothing`: for each of
  `stems.json`, `./stems.json`, `./sub dir/../stems.json`, `jobs/stems.json` and `.`, a `done` snapshot carrying
  that `stems_file` ends the job with exactly `stems_file must be an absolute path: <that value>`, exactly one
  signal, no third request, and neither a new track nor a new mixer channel. Make the process's working directory
  a directory that *does* hold a loadable `stems.json` (so an implementation that resolves the path would add two
  tracks and fail the slot) and put it back with a `QScopeGuard`, so the slot restores it whatever it asserts.

## Acceptance criteria (what the hidden check asserts, one line each)
1. `scope_only_allowed_files` - only the three files above changed; `submodules_untouched`.
2. `scope_out_of_scope_paths_untouched` - `include/AiSidecarClient.h`, `src/core/AiSidecarClient.cpp`,
   `include/StemBundle.h`, `src/core/StemBundle.cpp` unchanged.
3. `no_cmake_list_line_changes` - neither CMake list gains or loses a line about this work.
4. `header_code_unchanged` - `include/StemSplitJob.h` with its comments blanked is identical to the base.
5. `submit_names_audio_path` - `"audio_path"` appears in `src/core/StemSplitJob.cpp`.
6. `no_input_parameter_left` - `"input"` appears nowhere in it (comments blanked).
7. `result_names_stems_file` - `"stems_file"` appears in it.
8. `no_stems_json_name_left` - `stems_json` appears nowhere in it (comments blanked).
9. `the_relative_error_is_said_by_the_job` - the literal `stems_file must be an absolute path: ` is in it.
10. `guard_is_still_a_qpointer` - `QPointer<StemSplitJob>` still there; `job_id_still_arrives_through_a_local` -
    `&m_jobId` still nowhere.
11. `change_stays_small` - between 3 and 45 added lines and at most 25 deleted lines in
    `src/core/StemSplitJob.cpp`, comments included (section 5).
12. `test_names_audio_path` - the test file names `audio_path`; `test_drops_the_input_parameter` - its string
    `"input"` is gone; `test_has_every_required_slot` - the 13 slot names of section 7 are all in the file.
13. `build_ok`, `build_warning_free`, `unit_tests_pass`, `StemSplitJobTest_pass`, `demo_render_ok` - the standard
    gates: no new compiler warning, every unit test in `tests/CMakeLists.txt` green, the bundled demo still
    renders.
14. `new_fixtures_fail_on_the_unfixed_job` - your `StemSplitJobTest`, built against the **base** (unfixed)
    `src/core/StemSplitJob.cpp` and run, fails: your fixtures must really exercise the new names.
15-25. eleven hidden probe slots, run as one QtTest binary against a fake sidecar on 127.0.0.1 that speaks the
    real protocol: `submit_names_only_audio_path` (the one parameter, its exact value, `demucs`/`separate`, no
    `input` byte anywhere in the request, the poll uses the answered id),
    `a_relative_audio_path_reaches_the_sidecar_untouched`, `the_real_done_snapshot_adds_its_stem_tracks` (the
    snapshot above, verbatim, adds its two tracks sorted), `a_result_that_only_names_the_old_key_fails`
    (`stems_json` alone, pointing at a bundle that would load, is `no stems.json for job j7`),
    `a_missing_or_non_string_stems_file_fails_as_before` (missing, `7`, an object, `null`),
    `a_relative_stems_file_ends_the_job_naming_it` (`stems.json`, `./stems.json`, `./sub dir/../stems.json`,
    `jobs/stems.json`, `.` - each with its own exact message, while the CWD holds a loadable bundle, and nothing
    added), `an_empty_stems_file_is_reported_as_missing` (the order of rules 2 and 4.2/4.3),
    `an_absolute_stems_file_that_cannot_be_read_keeps_the_loader_message`,
    `a_running_snapshot_with_a_stems_file_does_not_finish_the_job` (progress only, then `cancelled`),
    `the_real_failed_snapshot_reports_the_sidecar_message` (the real error snapshot above),
    `a_job_that_is_over_is_never_started_again` (after the new error, two more `start()` calls send and emit
    nothing and `running()` stays false).

## Out of scope - do NOT touch
* `AiSidecarClient` (header and `.cpp`), `loadStemBundle()` / `StemBundle.cpp`, `StemImport`, the CMake lists.
* Renaming the constructor's `audioFile` parameter, adding a setter, a cancel, a retry, a job panel, or anything
  GUI.
* Making relative paths work (resolving them against some guessed directory, a `--jobs-dir` setting, a
  `provenance_file` lookup, the `artifacts` map): the answer is an error, that is the whole rule.
* Reading `artifacts`, `raw_dir` or `provenance_file` for anything.
* `launchSidecar()`, other jobs (`transcribe`), the timeout and progress arithmetic, WP-1025's lifetime guards.

## Git
* Branch `wp-1026-stemsplitjob-speak-real-sidecar`, created from the current HEAD (the integration base: do not switch to main first) at `57647037d118`.
* One commit, message `WP-1026: StemSplitJob - speak the sidecar's real protocol: audio_path, stems_file, no relative bundle paths`.
* Stage explicit paths only (never `git add -A`): the three source files above **plus this task file** as
  `TASKS/WP-1026-stemsplitjob-speak-real-sidecar.md`, with the handoff report filled in. The scope rule rejects
  any other path.
* **Do not push or merge**, no PR.

## Evidence to put in the handoff report
* The command that builds (`lz_build.sh "$PWD" --test`) and the line showing 0 warnings, plus the
  `StemSplitJobTest` output (`Totals: 16 passed, 0 failed` - 14 slots plus init/cleanup).
* One run showing a `done` job with the real snapshot adding its tracks, and one showing a relative `stems_file`
  ending with `stems_file must be an absolute path: stems.json` - the real output of your test slots.

---
## Handoff report - completed by the agent

### What changed
* `src/core/StemSplitJob.cpp` - 18 added, 4 deleted lines, all inside `submit()` and `poll()` plus their comments:
  the submit's one parameter is `audio_path` (value exactly as the constructor got it); the `done` branch reads
  `result.stems_file`; a `stems_file` that `QDir::isAbsolutePath()` rejects ends the job with
  `stems_file must be an absolute path: <value>` before `loadStemBundle()` is called. One include added
  (`<QDir>`). `"input"` and `stems_json` appear nowhere in the file; `QPointer<StemSplitJob>` guards and the
  job id through a local are untouched.
* `include/StemSplitJob.h` - doc comment only (section 6): names `"audio_path"`, `stems_file`, and the
  relative-path rule.
* `tests/src/core/StemSplitJobTest.cpp` - fixtures moved to the real field names, `doneSnapshot()` now answers
  with the real snapshot shape (`stems_file` plus `artifacts`/`raw_dir`/`provenance_file`, which the job must
  ignore), `stems_json_that_cannot_be_read_adds_nothing` renamed to `stems_file_that_cannot_be_read_adds_nothing`
  (a case added where the result names only the old key, pointing at a bundle that would load, and a `null`
  case), one new slot `a_relative_stems_file_names_it_and_adds_nothing`.

### Build, warning-free, all unit tests green
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/wp1026" | tail -1)
$ echo "$B"
<worktree>/build/wp1026
$ grep -c "warning:" "$B/lz_build.log"
0
$ grep "tests passed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 28
$ tail -4 "$B/lz_build.log"
26/28 Test #23: StemImportTest ...................   Passed    0.57 sec
27/28 Test #26: StemSplitJobTest .................   Passed   15.35 sec
28/28 Test #3: AiSidecarClientTest ..............   Passed   15.92 sec
Total Test time (real) =  15.92 sec
```
(The first full build of the tree reported the same: `grep -c "warning:"` -> 0,
`100% tests passed, 0 tests failed out of 28`.)

### StemSplitJobTest - 14 slots plus init/cleanup
```
$ "$B/tests/StemSplitJobTest"
...
PASS   : StemSplitJobTest::submit_posts_the_separate_job()
PASS   : StemSplitJobTest::progress_percent_from_the_snapshot()
PASS   : StemSplitJobTest::failed_job_reports_the_sidecar_message()
QDEBUG : StemSplitJobTest::tracks_are_added_and_nothing_existing_changes() the real done snapshot added 2 tracks: bass, drums
PASS   : StemSplitJobTest::tracks_are_added_and_nothing_existing_changes()
PASS   : StemSplitJobTest::stems_file_that_cannot_be_read_adds_nothing()
PASS   : StemSplitJobTest::a_relative_stems_file_names_it_and_adds_nothing()
PASS   : StemSplitJobTest::empty_stem_list_adds_nothing()
PASS   : StemSplitJobTest::one_request_at_a_time_and_a_late_answer_still_counts()
PASS   : StemSplitJobTest::poll_interval_is_the_timer_of_the_next_re_arm()
PASS   : StemSplitJobTest::job_deadline_ends_the_job_before_the_next_request()
PASS   : StemSplitJobTest::start_without_an_event_loop_still_submits_once()
PASS   : StemSplitJobTest::the_job_destroyed_during_the_submit_wait_sends_nothing_more()
PASS   : StemSplitJobTest::the_job_destroyed_during_a_status_wait_adds_no_tracks()
PASS   : StemSplitJobTest::a_slot_of_progress_may_destroy_the_job()
PASS   : StemSplitJobTest::cleanupTestCase()
Totals: 16 passed, 0 failed, 0 skipped, 0 blacklisted, 15345ms
```

A `done` job with the real snapshot adding its tracks (the QDEBUG line above is printed by
`tracks_are_added_and_nothing_existing_changes`, whose `doneSnapshot()` is the 2026-11-30 snapshot verbatim; the
slot also asserts `finished(2)`, the tracks named `bass`, `drums` in that order, one new mixer channel each, and
that nothing already in the song changed).

A relative `stems_file` ending the job, the real output of `a_relative_stems_file_names_it_and_adds_nothing`
(the process's CWD was a directory holding a loadable `stems.json` + two stem WAVs while these ran):
```
QDEBUG : ... a done snapshot with stems_file "stems.json" ended with: stems_file must be an absolute path: stems.json
QDEBUG : ... a done snapshot with stems_file "./stems.json" ended with: stems_file must be an absolute path: ./stems.json
QDEBUG : ... a done snapshot with stems_file "./sub dir/../stems.json" ended with: stems_file must be an absolute path: ./sub dir/../stems.json
QDEBUG : ... a done snapshot with stems_file "jobs/stems.json" ended with: stems_file must be an absolute path: jobs/stems.json
QDEBUG : ... a done snapshot with stems_file "." ended with: stems_file must be an absolute path: .
PASS   : StemSplitJobTest::a_relative_stems_file_names_it_and_adds_nothing()
```

### New fixtures really exercise the new names (criterion 14)
`src/core/StemSplitJob.cpp` put back to the base (`git show HEAD:src/core/StemSplitJob.cpp`), the test target
rebuilt in the same dir, and this test binary run unchanged:
```
$ grep -a "^FAIL\|^Totals" "$B/test_on_base.txt"
FAIL!  : StemSplitJobTest::submit_posts_the_separate_job() 'params.keys() == QStringList({"audio_path"})' returned FALSE. ()
FAIL!  : StemSplitJobTest::tracks_are_added_and_nothing_existing_changes() Compared values are not the same
   Actual   (failedSpy.count()): 1
   Expected (0)                : 0
FAIL!  : StemSplitJobTest::stems_file_that_cannot_be_read_adds_nothing() Compared values are not the same
   Actual   (failedSpy.at(0).at(0).toString()): "no stems.json for job j7"
   Expected (testCase.message)                : "cannot read /no/such/dir/stems.json"
FAIL!  : StemSplitJobTest::a_relative_stems_file_names_it_and_adds_nothing() Compared values are not the same
   Actual   (failedSpy.at(0).at(0).toString())                               : "no stems.json for job j7"
   Expected (QString("stems_file must be an absolute path: ") + relativePath): "stems_file must be an absolute path: stems.json"
FAIL!  : StemSplitJobTest::empty_stem_list_adds_nothing() Compared values are not the same
   Actual   (failedSpy.at(0).at(0).toString()): "no stems.json for job j7"
   Expected (QString("no stems"))             : "no stems"
Totals: 11 passed, 5 failed, 0 skipped, 0 blacklisted, 12466ms
```
The fixed file was restored straight after, rebuilt, and the suite is green again (above).

### Demo render
```
$ "$B/lmms" render data/projects/demos/Ashore.mmpz -f wav -o "$B/demo.wav"; echo $?
Done
render exit=0
-rw-rw-r-- 1 ... 22377560 ... build/wp1026/demo.wav
```

### Scope
```
$ git status --porcelain
 M include/StemSplitJob.h
 M src/core/StemSplitJob.cpp
 M tests/src/core/StemSplitJobTest.cpp
?? TASKS/WP-1026-stemsplitjob-speak-real-sidecar.md
$ git diff --numstat
10      8       include/StemSplitJob.h
18      4       src/core/StemSplitJob.cpp
105     14      tests/src/core/StemSplitJobTest.cpp
```
`include/AiSidecarClient.h`, `src/core/AiSidecarClient.cpp`, `include/StemBundle.h`, `src/core/StemBundle.cpp`
and both CMake lists are untouched; no submodule path was written to. With its comments blanked,
`include/StemSplitJob.h` diffs clean against the base (header code identical).

PROPOSE: `launchSidecar()` should always start the sidecar with an **absolute** `--jobs-dir`, so the
`stems_file must be an absolute path` rule this package adds can only ever be hit by a sidecar someone started
by hand. Out of scope here; no code changed for it.
