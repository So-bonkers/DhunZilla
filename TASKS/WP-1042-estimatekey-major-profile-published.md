---
id: WP-1042
title: EstimateKey - the MAJOR profile becomes the published Krumhansl-Kessler table (WP-1020 shipped wrong numbers)
phase: C
status: ready
depends_on: [WP-1020]
estimate_agent_hours: 2
human_review: none
touches: [src/core/EstimateKey.cpp, tests/src/core/EstimateKeyTest.cpp, tests/src/core/DetectClipKeyTest.cpp, tests/src/core/DetectKeyWindowTest.cpp, tests/src/core/EstimateKeyFromAudioTest.cpp]
---

## Context - why this exists

`src/core/EstimateKey.cpp` (WP-1020) scores a duration-weighted pitch-class histogram against 24 candidates -
12 tonics x 2 modes - by Pearson correlation with two Krumhansl-Kessler profiles. The comment over the tables
says the major one is the published Krumhansl-Kessler major profile. **It is not.** The file holds

```
6.35, 2.23, 2.68, 3.52, 2.33, 4.38, 1.76, 6.35, 2.53, 2.68, 2.52, 3.66
```

which is not that table; the numbers came from the WP-1020 drafting stage, and WP-1020's own check and oracle
agreed with them, so nothing in the tree ever disagreed. The published profile - Krumhansl & Kessler (1982),
and Table 4.1 of Krumhansl, *Cognitive Foundations of Musical Pitch* (1990), index 0 = the tonic, index 1 the
semitone above it - is

```
6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
```

The **minor** profile in the file (`6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17`) *is*
the published one; keep it exactly as it is.

This is a bug found on real music, not a tuning question. Measured by the planner on 2026-12-01 (numpy prototype
of the WP-1036 chroma, 23 preludes of the Well-Tempered Clavier, CC0): with the shipped table the detector names
the right key for **6 of 23**, with the published one for **17 of 23**, and **9 of 12** on the half that was held
back. The code as merged today (WP-1020 profile + WP-1030/WP-1036 chroma) gives **10 of 23**. The merge gate for
this package is the planner's real run `loop-lmms/e2e/key_run.sh` on those 23 preludes reaching **at least 15 of
23**; that run is not in this repository and is not part of your work - you change the table and the tests.

Measured by this draft on the material already in the repository (base commit `3469d697c1d0`; the numbers below
were taken one commit earlier, at `98f53ae52af8`, and the commit between them - WP-1024 - changes none of this
code and no demo project, so they still hold; the demo projects have no ground-truth key, so these are the facts,
not a score):

- Rendering all 33 projects of `data/projects/demos` to WAV gives **32 renders** (`Thaledric-Armageddon` aborts
  without writing a file); **2 of those render to digital silence** (`Oglsdl-Dr8v2`, `unfa-Spoken`) and are refused
  as before. Of the **30** answered, `estimateKeyFromAudio` keeps its key on **22** and answers a **different key
  on 8** - e.g. `TobyDox-Psycho` shipped **D minor** 0.6335 (runner-up G minor 0.5164) and now answers
  **A# major** 0.6676 (runner-up D minor 0.6335); `Skiessi-TurningPoint` shipped **A major** 0.8529 and now
  answers **A minor** 0.8340. Scores over the 30 run 0.4088 .. 0.8529 with the shipped table and 0.3779 .. 0.8744
  with the published one; 9 went up, 6 went down, 15 unchanged.
- The hand-made note-list fixtures get **much** stronger: C-F-G-C moves from 0.791843 to **0.958946**, the
  C major scale stops answering A minor and names **C major** (0.901352), and the audio chord fixtures move from
  ~0.76-0.79 to ~0.84-0.95.
- One number gets *worse*, and this is expected: the 24 synthetic chord fixtures of `EstimateKeyFromAudioTest`
  name their own tonic in 23 of 24 cases with the shipped table and in **19 of 24** with the published one. The
  five misses are `C minor`, `C# minor`, `D minor`, `E minor` and `G# minor` - each a lone triad, each answered by
  **its own relative major** (measured: C minor -> D# major, C# minor -> E major, D minor -> F major,
  E minor -> G major, G# minor -> B major), because a bare triad has
  only three pitch classes of evidence and the published minor profile's strong third degree (5.38) no longer
  outweighs a major profile that fits the same three notes. That is what the published profile does; do not
  "fix" it by touching the algorithm.

## Spec - normative

1. In `src/core/EstimateKey.cpp`, the array `majorProfile` holds exactly these twelve numbers, in this order
   (index 0 = the tonic, index 11 the semitone below it):

   ```
   6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
   ```

   They are the published table - Krumhansl & Kessler (1982), Table 4.1 of Krumhansl, *Cognitive Foundations of
   Musical Pitch* (1990) - copied, not recomputed, not re-scaled, not rounded, and not reordered.
2. `minorProfile` keeps the twelve numbers it has: `6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69,
   3.34, 3.17`. Not one of them changes.
3. Nothing else in `src/core/EstimateKey.cpp` changes: not `pitchClasses`, `candidates` or `scoreTolerance`, not
   `pitchClassOf`, `allEqual`, `correlation`, `candidateScore`, `runnerUpIndex` or `estimateKey`, not the order of
   the 24 candidates (tonic 0 major, tonic 0 minor, tonic 1 major, ...), not the rule that a tie is resolved by
   candidate order, not the histogram or its normalisation. The change in that file is the twelve numbers and the
   comment above them: with the comments and the twelve numbers of the two profiles taken away, the rest of the
   file is identical to the base file.
4. The comment above the two arrays currently states a source the numbers do not match. It must say where the
   numbers come from - the published tables of Krumhansl & Kessler (1982), the major one being Table 4.1 of
   Krumhansl (1990), *Cognitive Foundations of Musical Pitch*, and that index 0 is the tonic. What the comment has
   to name is those four things - the words `Krumhansl`, `1982`, `1990` and `Table 4.1`, not a paraphrase of them -
   and which index is the tonic.
5. Every key, score and runner-up pinned in the four test files below was computed with the wrong table. Each one
   is **recomputed**, and each test keeps checking the same property it checked before. Loosening a tolerance,
   deleting an assertion, replacing an exact pin with "in some range", or dropping a fixture is not allowed.
   Where a value below says **KEY CHANGED**, the test must still assert the fixture's new answer exactly, and a
   fixture that was written to name a known key must still name that key (see rule 6). Concretely, in those four
   files:
   - every new number the tables below quotes appears in the file, and every old number they quote is gone from
     the test code (a comment may remember the old value; the assertion may not);
   - per file, the count of `QCOMPARE`, `QVERIFY` and `QVERIFY2` and the number of test slots do not go down: no
     assertion, fixture or slot is deleted, skipped over or merged into another one;
   - no test is disabled: no `QSKIP`, no `#if 0` block, no commented-out slot declaration;
   - the file-scope tolerance constants keep the values the base file gives them - `scoreTolerance` = 1e-6 and
     `shiftTolerance` = 1e-9 in `EstimateKeyTest`, `weightRelTolerance` = 1e-5, `weightAbsFloor` = 1e-6 and
     `scoreAbsTolerance` = 1e-4 in `EstimateKeyFromAudioTest`. The other two tests pin strings exactly and have
     no tolerance to keep.
6. A fixture whose notes spell one key must still be answered with that key after the change: `C-F-G-C` ->
   **0 major** (C major), `A-D-E-A` -> **9 minor**, `G-C-D-G` -> **7 major** (G major), `D-G-Bb-F` -> **2 minor**
   (D minor), the C major scale -> **0 major**, the short clip arpeggio -> **11 minor**, the long clip arpeggio and
   the window test's fixture -> **9 minor**, the clamped window -> **0 major**, and the audio chord fixtures
   `C major`, `C# major`, `F# major`, `A major`, `A minor` -> their own tonic and mode. The only fixtures that
   change to a *different* key are the ones marked **KEY CHANGED** below, and every one of those is a thin
   three-chord-progression or lone-triad fixture answered by a relative or parallel key - that is what the
   published profile does. If a fixture from the list above stops naming its key, the table was typed wrong: fix
   the table, do not change the expectation.
7. The four test files that change are exactly `tests/src/core/EstimateKeyTest.cpp`,
   `tests/src/core/DetectClipKeyTest.cpp`, `tests/src/core/DetectKeyWindowTest.cpp` and
   `tests/src/core/EstimateKeyFromAudioTest.cpp`. No new test file, no new line in `tests/CMakeLists.txt`, no
   change to any header, to `src/core/DetectClipKey.cpp`, to `src/core/EstimateKeyFromAudio.cpp` or to the GUI.

### Recomputed values

`estimateKey()` is deterministic, so these are the answers, measured against a build of this change (12 decimals
where the test uses them, 6 where it does not). Old -> new; **KEY CHANGED** means the reported tonic or mode moved.

`tests/src/core/EstimateKeyTest.cpp` - key/score, then runner-up:

Tonics are printed as numbers because that is what the test asserts; 0 = C, 7 = G. The rows live in these slots:
`major_and_minor_progressions_get_their_key()` (C-F-G-C, A-D-E-A minor, ii-V-i in C, ii-V-i with C twice, G-C-D-G,
D-G-Bb-F), `scales_and_melodies_get_their_key()` (the three scale/melody rows),
`pitch_classes_wrap_over_octaves_and_negative_keys()` (`keys -12, 0, 12, 24`, `key -1`),
`empty_input_and_an_all_equal_histogram_give_no_result()` (`all twelve + one more C`), and
`huge_lengths_and_note_order_change_nothing()` (the last row). No other slot of that file changes.

| fixture | old key/score | new key/score | old runner-up | new runner-up |
|---|---|---|---|---|
| C-F-G-C | 0 major 0.791843 | 0 major 0.958946 | 4 minor 0.703409 | **7 major 0.744557** |
| A-D-E-A minor | 9 minor 0.925855 | 9 minor 0.925855 (same) | 9 major 0.848739 | **0 major 0.651717** |
| ii-V-i in C | 7 major 0.722440 | 7 major 0.881014 | 2 major 0.661505 | **0 major 0.672587** |
| ii-V-i with C twice | **4 minor 0.713591** | **7 major 0.876784** | 7 major 0.699679 | **0 major 0.846437** |
| G-C-D-G | 7 major 0.791843 | 7 major 0.958946 | 11 minor 0.703409 | **2 major 0.744557** |
| D-G-Bb-F | 2 minor 0.934168 | 2 minor 0.934168 (same) | 2 major 0.648419 | **5 major 0.791313** |
| C major scale | **9 minor 0.756305** | **0 major 0.901352** | 0 major 0.673852 | **9 minor 0.756305** |
| C major scale, one C of 32 | 0 major 0.684277 | 0 major 0.834086 | unchanged | unchanged |
| melody, first note of 32 | 0 major 0.693430 | 0 major 0.850176 | unchanged | unchanged |
| melody, equal lengths | 0 major 0.693947 | 0 major 0.914226 | unchanged | unchanged |
| keys -12, 0, 12, 24 | **0 minor 0.684191** | **0 major 0.684473** | 0 major 0.598545 | **0 minor 0.684191** |
| key -1 | **11 minor 0.684191** | **11 major 0.684473** | 4 major 0.598545 | **11 minor 0.684191** |
| all twelve + one more C | **0 minor 0.684191** | **0 major 0.684473** | 0 major 0.598545 | **0 minor 0.684191** |
| C-F-G-C, every length x 1e8 | 0 major 0.791843 | 0 major 0.958946 | 4 minor 0.703409 | **7 major 0.744557** |

The ties fixtures of `ties_resolve_by_the_candidate_order()` change shape and must be re-derived, not deleted:

- one note C: with the wrong table this answered **0 minor 0.684191** with runner-up **0 major 0.598545** - the
  wrong table put 6.35 at both the tonic and the fifth, which makes two *majors* a fifth apart tie at 0.598545,
  and both of them lose to the minor profile. With the published table it is **0 major 0.684473**, runner-up
  **0 minor 0.684191**: still no tie (the gap is 2.81e-04, far outside `scoreTolerance`), so the fixture asserts
  the key *and* `std::fabs(score - runnerUpScore) > 1e-9`. The comment that explains the old answer has to be
  rewritten with it.
- one note B: **11 minor 0.684191** / runner-up **4 major 0.598545** becomes **11 major 0.684473**, runner-up
  **11 minor 0.684191**, with the same non-tie assertion.
- C and F# (a tritone apart, equal lengths) is an exact tie before and after, but the tied pair moves:
  **0 minor 0.281052** / **6 minor 0.281052** becomes **0 major 0.337232** / **6 major 0.337232** to the last bit
  (the two minors now sit 0.056 below). The invariant behind it is `profile[0] + profile[6]`: with the published
  table that sum is the same under tonic 0 and tonic 6, so the two majors of a tritone pair score identically and
  candidate order names C.
- the whole-tone set (all twelve notes, six pitch classes touched evenly) ties before and after, and the answer
  moves: **1 major 0.262168** / **3 major 0.262168** becomes **0 major 0.067952** / **2 major 0.067952** - the six
  even-tonic majors tie and candidate order picks C.
- in `a_transposed_tie_may_keep_the_reported_tonic()`, transposing keeps the reported answer identical: single
  note +7 goes **7 minor 0.684191** / runner-up
  **0 major 0.598545** -> **7 major 0.684473** / **7 minor 0.684191**; C+F# +6 stays exactly the untransposed
  answer, **0 major 0.337232**; whole-tone +2 stays **0 major 0.067952**.

`tests/src/core/DetectClipKeyTest.cpp` - the string `describe(detectClipKey(...))` returns:

The first column names the fixture; the test slot it lives in is given with it, and where a fixture appears in
several slots they are listed together.

| slot | old | new |
|---|---|---|
| notes in the order of the clip - `notes_map_in_the_order_of_the_clip()` | `0 major 0.828806133, runner-up 7 major 0.644167473` | **`0 major 0.707696865, runner-up 7 major 0.707696865`** - an exact tie now (96 ticks of C, 8 of E, 192 of G), so the comment has to say that |
| step notes - `step_notes_never_count()` | `0 major 0.738334300, runner-up 4 minor 0.677542026` | `0 major 0.868811904, runner-up 4 minor 0.677542026` (same runner-up) |
| short triad - `the_weight_is_the_length_in_ticks()` | `11 minor 0.670726390, runner-up 4 major 0.636028688` | **`11 minor 0.670726390, runner-up 11 major 0.669656971`** |
| long triad - `the_weight_is_the_length_in_ticks()` | `9 minor 0.787234447, runner-up 4 major 0.711224834` | **`9 minor 0.787234447, runner-up 4 minor 0.574482169`** |
| doubled notes and single A - both in `the_weight_is_the_length_in_ticks()`; zero and negative lengths - `zero_and_negative_lengths_are_handed_over()`; nothing else - `nothing_else_is_filtered()`; mute/solo/tempo - `mute_solo_and_tempo_do_not_change_the_answer()` (5 slots, all pinned to the same string) | `9 minor 0.888553105, runner-up 9 major 0.777647146` | **`9 minor 0.888553105, runner-up 0 major 0.600674041`** |
| unclamped window - `keys_over_the_midi_range_are_not_clamped()` | **`9 major 0.555797993, runner-up 1 major 0.478117647`** | **`9 minor 0.461947097, runner-up 8 major 0.454215676`** - KEY CHANGED (A major -> A minor) |
| clamped window - `keys_over_the_midi_range_are_not_clamped()` | **`4 minor 0.679701580, runner-up 0 major 0.619614506`** | **`0 major 0.752580205, runner-up 4 minor 0.679701580`** - KEY CHANGED (E minor -> C major) |
| all twelve + one more C - `no_answer_when_there_is_nothing_to_correlate()` | `0 minor 0.684191175, runner-up 0 major 0.598544911` | **`0 major 0.684472695, runner-up 0 minor 0.684191175`** |

One of these slots checks that counting notes instead of weighing them would answer *differently*; that assertion
must stay a real check, not a vacuous one. With the published table the short triad no longer serves: counting its
notes gives `11 minor 0.605136974`, the key the slot already pins, so `!startsWith("4 major")` says nothing there.
Move that negative assertion to the **long triad** fixture of `the_weight_is_the_length_in_ticks()`, where
counting does change the answer: `QVERIFY(!describe(detectClipKey(&longTriad.clip)).startsWith("11 minor"))` (the
literal it must test is `"11 minor"`). The `"4 major"` form must not survive anywhere in the file - it is the
vacuous one. `every_tonic_and_both_modes_have_a_name()` still names "A minor" and "C major", unchanged.

`tests/src/core/DetectKeyWindowTest.cpp`: one pinned line changes in `window_shows_key_score_and_runner_up()`,
`"Runner-up: A major (0.778)"` -> **`"Runner-up: C major (0.601)"`**. `"Key: A minor"` and `"Score: 0.889"` stay
in that slot. No other slot of that file changes.

`tests/src/core/EstimateKeyFromAudioTest.cpp` - the rows live in these slots: the flat synthetic chromagram in
`the_weights_are_per_window_magnitude_shares()`, both music-like body rows in
`a_short_loud_passage_in_another_key_does_not_win()`, and every chord row together with the 24-tonic sweep in
`a_chord_progression_is_detected_in_its_key()`. No other slot of that file changes.

| fixture | old | new |
|---|---|---|
| flat synthetic chromagram | score 0.3378, runner-up 0.3052, gap 0.0326 | **score 0.3052, runner-up 0.2990, gap 0.0062** (D# minor ahead of G# major) |
| music-like body at 44100 | **1 minor 0.6921**, runner-up 4 major 0.5899 | **4 major 0.8499**, runner-up **1 minor 0.6921** |
| music-like body at 48000 | 9 major 0.7530, runner-up 0.6781 | **9 major 0.9400**, runner-up **0.7863** |
| chord C major @44100 | 0 major 0.7610, runner-up 0.7553 | **0 major 0.8971, runner-up 0.8056** |
| chord C# major @44100 | **5 minor 0.7801, runner-up 0.7454** | **1 major 0.8536, runner-up 0.8306** - KEY CHANGED, and it now names C# major, so the comment that explained why it is *not* C# major must go |
| chord F# major | 6 major 0.7873, runner-up 0.6987 | **6 major 0.9455, runner-up 0.7638** |
| chord A major | 9 major 0.7969, runner-up 0.6561 | **9 major 0.9475, runner-up 0.7866** |
| chord A minor | 9 minor 0.8595, runner-up 0.5832 | **9 minor 0.8595, runner-up 0.7834** (score unchanged, runner-up up) |
| chord C# minor | 1 minor 0.8139, runner-up 0.5814 | **4 major 0.8352, runner-up 0.8139** - KEY CHANGED (E major, its relative major) |
| chord E minor | 4 minor 0.7794, runner-up 0.5740 | **7 major 0.8056, runner-up 0.7794** - KEY CHANGED (B major, its relative major) |
| 24-tonic sweep | `named >= 21`, 23 of 24 named with the shipped table | **`named >= 19`**, the measured value; the comment names the five misses (C minor, C# minor, D minor, E minor, G# minor), each answered by its own relative major: E-flat, E, F, G and B major |

The sweep threshold is a measured count, not a loosened one: 19 is what the published profile achieves on those
24 synthetic triads, and the assertion fails at 18. The `QVERIFY2` must read `named >= 19` - the base file's
`named >= 21` must not survive anywhere, and neither may any other threshold of 20 or more. The comment in the slot must say the number it measured and
which five miss - and it may say why (a lone triad is thin evidence, and real music scores 6 of 23 with the wrong
profile against 17 of 23 with the published one). A comment that explains why an answer is *not* the key the
fixture is named after is wrong once the answer is that key: rewrite it with the value.

## Acceptance criteria

1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test` succeeds with **0 warnings**, and every
   unit test passes. Run them as the binaries the build leaves in `<build-dir>/tests/<Name>Test` (that build dir
   registers nothing with `ctest` - `ctest -N` there reports `Total Tests: 0`).
2. `EstimateKeyTest`, `DetectClipKeyTest`, `DetectKeyWindowTest` and `EstimateKeyFromAudioTest` pass, with the
   values above; nothing was deleted, skipped or widened to make them pass. The recomputed answers are checked at
   all three levels - `estimateKey()` on a note list, `detectClipKey()` on a clip and
   `estimateKeyFromAudio()` on rendered audio - not only at the first one.
3. `majorProfile` in `src/core/EstimateKey.cpp` is, numerically and in order, the published table quoted in
   rule 1; `minorProfile` is unchanged; each has twelve entries.
4. The diff against the base commit touches only the five files in `touches:`, and in `src/core/EstimateKey.cpp`
   it is only the twelve numbers and the comment above them.
5. `lmms render` of a demo project still works (`demo_render_ok` is part of the normal gates) - the table change
   must not disturb anything outside the key estimate.
6. Informational, for the human reading the handoff - not something the acceptance check can grade: in your
   Handoff report, quote the twelve numbers as they are in the file after your change, the four test binaries'
   pass lines, and one line per fixture whose key changed, old -> new.

## Out of scope

- Any change to the algorithm: the histogram, the normalisation, `scoreTolerance`, the candidate order, the tie
  rule, the runner-up rule, the header, the public API.
- `src/core/DetectClipKey.cpp`, `src/core/EstimateKeyFromAudio.cpp` (the chromagram), `include/MidiClipView.h`
  and the GUI: their tests change only because their pinned *answers* change.
- The 24-triad sweep result (19 of 24). It is not to be improved here; the profile is what it is.
- `TASKS/WP-1020-estimatekey-musical-key-list.md`: it quotes the wrong twelve numbers and claims a single pitch
  class ties major against minor. It is not a code file and is not yours to edit - the plan carries the fix.
- The real-music run (`loop-lmms/e2e/key_run.sh`, the 23 preludes, the >= 15 of 23 merge gate): the planner runs
  it, it is not in this repository, and you cannot check it here.
- Any other test file, any new test, any new dependency.

## Git

- Branch `wp-1042-published-major-profile`, from the current HEAD (the integration base: do not switch to main first).
- One commit, message `WP-1042: EstimateKey - the published Krumhansl-Kessler major profile`.
- Stage the five paths explicitly (`git add src/core/EstimateKey.cpp tests/src/core/EstimateKeyTest.cpp
  tests/src/core/DetectClipKeyTest.cpp tests/src/core/DetectKeyWindowTest.cpp
  tests/src/core/EstimateKeyFromAudioTest.cpp`). Never `git add -A`.
- Do not push or merge.

## Handoff report - completed by the agent

Branch `wp-1042-published-major-profile` off the integration base `3469d697c1d0`, one commit
`WP-1042: EstimateKey - the published Krumhansl-Kessler major profile`, the five `touches:` paths
staged explicitly plus this task file (installed by the runner, unworded). Not pushed, not merged.

### Criterion 3 - the twelve numbers as they sit in the file after the change

`src/core/EstimateKey.cpp`, the whole of the diff in that file (criterion 4: the comment plus the
major line, nothing else - `pitchClasses`, `candidates`, `scoreTolerance`, `pitchClassOf`,
`allEqual`, `correlation`, `candidateScore`, `runnerUpIndex`, `estimateKey`, the candidate order,
the tie rule and the histogram are untouched):

```
@@ -39,10 +39,11 @@ constexpr int candidates = 2 * pitchClasses;
 // candidate order below and not by floating-point noise.
 constexpr double scoreTolerance = 1e-9;
 
-// The Krumhansl-Kessler key profiles. Index 0 is the tonic, index 1 the semitone
-// above it, up to index 11.
+// The published Krumhansl-Kessler key profiles: Krumhansl & Kessler (1982), the
+// major one as Table 4.1 of Krumhansl, "Cognitive Foundations of Musical Pitch"
+// (1990). Index 0 is the tonic, index 1 the semitone above it, up to index 11.
 constexpr std::array<double, pitchClasses> majorProfile = {
-	6.35, 2.23, 2.68, 3.52, 2.33, 4.38, 1.76, 6.35, 2.53, 2.68, 2.52, 3.66
+	6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
 };
 constexpr std::array<double, pitchClasses> minorProfile = {
 	6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17
```

Twelve entries each; `minorProfile` is byte-identical to the base file (it is in the context of the
hunk above, unchanged). The comment names Krumhansl, 1982, 1990, Table 4.1 and that index 0 is the
tonic.

The whole change is those five files (`git diff --stat` against the base):

```
 src/core/EstimateKey.cpp                    |  7 ++-
 tests/src/core/DetectClipKeyTest.cpp        | 41 ++++++------
 tests/src/core/DetectKeyWindowTest.cpp      |  2 +-
 tests/src/core/EstimateKeyFromAudioTest.cpp | 73 ++++++++++++----------
 tests/src/core/EstimateKeyTest.cpp          | 102 +++++++++++++++-------------
 5 files changed, 125 insertions(+), 100 deletions(-)
```

### Criterion 1 - build and unit tests

```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test
exit=0
/home/shubhankar_dgx/qwen-scratch/par/WP-1042-estimatekey-major-profile-published/build/lzb.jk64Mf
```

Warnings in that build's full log (`$B/lz_build.log`), `grep -ci warning` = **0**. ctest out of the
same log:

```
 7/36 Test #11: DetectClipKeyTest ................   Passed    1.95 sec
 9/36 Test #15: EstimateKeyTest ..................   Passed    0.02 sec
14/36 Test #12: DetectKeyWindowTest ..............   Passed    1.89 sec
21/36 Test #14: EstimateKeyFromAudioTest .........   Passed    0.86 sec
100% tests passed, 0 tests failed out of 36
Total Test time (real) =  21.57 sec
```

### Criterion 2 - the four binaries, from that build dir

```
$ export QT_QPA_PLATFORM=offscreen
$ $B/tests/EstimateKeyTest           Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
$ $B/tests/DetectClipKeyTest         Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 2162ms
$ $B/tests/DetectKeyWindowTest       Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 2111ms
$ $B/tests/EstimateKeyFromAudioTest  Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 821ms
```

Nothing was deleted, skipped or widened. Per file, base -> now (`grep -c`, and 0 `QSKIP` / 0 `#if 0`
in all four both before and after):

| file | QCOMPARE | QVERIFY2 | QVERIFY( | test slots |
|---|---|---|---|---|
| EstimateKeyTest.cpp | 0 -> 0 | 26 -> **28** | 3 -> 3 | 11 -> 11 |
| DetectClipKeyTest.cpp | 67 -> 67 | 0 -> 0 | 12 -> 12 | 12 -> 12 |
| DetectKeyWindowTest.cpp | 99 -> 99 | 18 -> 18 | 17 -> 17 | 7 -> 7 |
| EstimateKeyFromAudioTest.cpp | 29 -> 29 | 123 -> 123 | 38 -> 38 | 13 -> 13 |

The two extra `QVERIFY2` are the "this pair is *not* a tie" assertions for a single note C and a
single note B that the spec asks for. The file-scope tolerances are the base values:
`scoreTolerance = 1e-6`, `shiftTolerance = 1e-9`, `weightRelTolerance = 1e-5`, `weightAbsFloor = 1e-6`,
`scoreAbsTolerance = 1e-4`; the window test pins strings.

Every recomputed value came from the build, not from arithmetic by hand: the first build - table
changed, tests not yet - failed with exactly the values the spec's tables quote, and those became the
expectations. Sample of that run's output:

```
FAIL! : ... (C-F-G-C: score 0.958946, want 0.791843)
FAIL! : ... (C-F-G-C: runner-up G major 0.744557, want E minor 0.703409)
FAIL! : ... (C major scale: key C major 0.901352, want A minor 0.756305)
FAIL! : ... (keys -12, 0, 12, 24: key C major 0.684473, want C minor 0.684191)
FAIL! : ... (whole-tone scale: key C major 0.067952, want C# major 0.262168)
```

The answers are checked at all three levels: `estimateKey()` on a note list (EstimateKeyTest),
`detectClipKey()` on a clip at 9 decimals (DetectClipKeyTest, and the window's three lines in
DetectKeyWindowTest), and `estimateKeyFromAudio()` on rendered audio (EstimateKeyFromAudioTest).
Rule 6 holds: C-F-G-C 0 major, A-D-E-A 9 minor, G-C-D-G 7 major, D-G-Bb-F 2 minor, the C major scale
0 major, the short clip triad 11 minor, the long clip triad and the window's triad 9 minor, the
clamped window 0 major, and the chord fixtures C major, C# major, F# major, A major, A minor name
their own tonic and mode.

The negative assertion in `the_weight_is_the_length_in_ticks()` moved from the short triad to the
long triad as required, and it is a real check, measured: the long triad weighed answers
`9 minor 0.787234447`, and the same clip counted note-by-note answers
`11 B minor 0.605136974`, so `!startsWith("11 minor")` fails if the weight ever becomes a note count.
No `"4 major"` literal survives in that file.

The 24-triad sweep: `QVERIFY2(named >= 19, ...)`, and 19 is the measured count, not a guessed one -
probed by temporarily raising the threshold to 20 in a scratch build and reading the failure message
(the file as committed says 19):

```
FAIL! : ... 'named >= 20' returned FALSE. (only 19 of 24 fixtures named their own key:
  C minor @ 48000: D# major; C# minor @ 48000: E major; D minor @ 48000: F major;
  E minor @ 48000: G major; G# minor @ 48000: B major; )
```

Those are exactly the five the slot's comment names.

### Criterion 5 - render still works

```
$ $B/lmms render "$PWD/data/projects/demos/Ashore.mmpz" -f wav -o /tmp/wp1042_ashore.wav
Loading project...
Done
-rw-rw-r-- 1 ... 22377560 Dec  2 03:33 /tmp/wp1042_ashore.wav
```

(Also checked earlier against `data/projects/demos/Alf42red-Mauiwowi.mmpz`: 17431640 bytes.)

### Criterion 6 - fixtures whose reported key moved, old -> new

`estimateKey()` on a note list (EstimateKeyTest):

- ii-V-i with C twice: `E minor (4) 0.713591` -> **`G major (7) 0.876784`**
- C major scale: `A minor (9) 0.756305` -> **`C major (0) 0.901352`**
- keys -12, 0, 12, 24: `C minor 0.684191` -> **`C major 0.684473`**
- key -1: `B minor 0.684191` -> **`B major 0.684473`**
- chromatic + one C: `C minor 0.684191` -> **`C major 0.684473`**
- one note C: `C minor 0.684191` (runner-up `C major 0.598545`, a tie between two majors under the
  old table) -> **`C major 0.684473`**, runner-up `C minor 0.684191`, no longer a tie
- one note B: `B minor 0.684191` -> **`B major 0.684473`**, same non-tie
- C + F#: tied pair `0 minor 0.281052 / 6 minor 0.281052` -> **`0 major 0.337232 / 6 major
  0.337232`** (still an exact tie, the majors now on top)
- whole-tone set: tied `1 major 0.262168 / 3 major 0.262168` -> **`0 major 0.067952 / 2 major
  0.067952`**
- single note transposed by 7: `7 minor 0.684191` -> **`7 major 0.684473`**; C + F# + 6 stays the
  untransposed answer, **`0 major 0.337232`**

`detectClipKey()` (DetectClipKeyTest) and the window (DetectKeyWindowTest):

- unclamped window: **`9 major 0.555797993` -> `9 minor 0.461947097`** (A major -> A minor), runner-up
  `8 major 0.454215676`
- clamped window: **`4 minor 0.679701580` -> `0 major 0.752580205`** (E minor -> C major), runner-up
  `4 minor 0.679701580`
- chromatic + one C: `0 minor 0.684191175` -> **`0 major 0.684472695`**
- window over the A-C-E triad: `"Key: A minor"` and `"Score: 0.889"` unchanged,
  `"Runner-up: A major (0.778)"` -> **`"Runner-up: C major (0.601)"`**

`estimateKeyFromAudio()` (EstimateKeyFromAudioTest):

- flat synthetic chromagram: `D# major 0.3378 / runner-up 0.3052` -> **`D# minor 0.3052 / runner-up
  G# major 0.2990`**, gap 0.0062
- music-like body @44100: **`C# minor (1) 0.6921` -> `E major (4) 0.8499`** (the relative major of the
  body; the foreign G# minor chords are still neither key nor runner-up), runner-up `1 minor 0.6921`
- chord C# major @44100: **`F minor (5) 0.7801` -> `C# major (1) 0.8536`** - it now names its own key,
  so the comment that explained why it does not is gone
- chord C# minor: **`C# minor (1) 0.8139` -> `E major (4) 0.8352`** (its relative major)
- chord E minor: **`E minor (4) 0.7794` -> `G major (7) 0.8056`** (its relative major)

Everything else moved in score only: C-F-G-C 0.791843 -> 0.958946, the melody rows 0.693430 ->
0.850176 and 0.693947 -> 0.914226, the clip melody 0.738334300 -> 0.868811904, chords C major
0.7610 -> 0.8971, F# major 0.7873 -> 0.9455, A major 0.7969 -> 0.9475, A minor's score unchanged at
0.8595 with its runner-up up to 0.7834, the body at 48000 0.7530 -> 0.9400.

### Notes for the human

- Two comments in `DetectClipKeyTest` stated hypotheticals that the published profile makes false -
  "20 steps at key 69 would ... make it A minor" (it now moves that score to 0.835609580 and leaves it
  C major) and "leaving [the silent note] out would answer A major" (it answers A minor at
  0.830893559). Both are recomputed in place of the false claim; the assertions they describe are
  unchanged and still bite. Likewise the "the answer turns major" line over the C-major-scale-plus-C
  fixture in `EstimateKeyTest`, which is now C major either way.
- `notes_map_in_the_order_of_the_clip()` is an exact tie now (96 ticks of C, 8 of E, 192 of G score
  C major and G major identically at 0.707696865); the slot still pins the whole string, and its
  comment says so instead of describing the old gap.
- Not touched, per the task: the algorithm, the header, `DetectClipKey.cpp`, `EstimateKeyFromAudio.cpp`,
  the GUI, `tests/CMakeLists.txt`, and `TASKS/WP-1020-*.md`. The real-music gate
  (`loop-lmms/e2e/key_run.sh`, >= 15 of 23) is the planner's to run - nothing here checks it.
