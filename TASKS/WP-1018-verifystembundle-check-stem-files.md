---
id: WP-1018
title: verifyStemBundle() - check every stem file of a bundle against the hash, frame count, sample rate and channels the bundle claims
phase: B
status: ready
depends_on: [WP-1003]
estimate_agent_hours: 1.5
human_review: none
touches: [include/StemIntegrity.h, src/core/StemIntegrity.cpp, src/core/CMakeLists.txt, tests/src/core/StemIntegrityTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
The AI sidecar writes `stems.json` next to its stem WAVs (`<ws>/openpattern/docs/spec/stem-bundle.md`: shared
`sample_rate`, `channels`, `frames`, and per stem a `file`, `frames` and the `sha256` of the WAV's bytes).
`loadStemBundle()` (`include/StemBundle.h`, on `main`) already reads that file and rejects a malformed one, but it
only looks at the JSON: it never opens a stem file except to check that it exists, and it throws the `sha256`
values away. A stem WAV can still be wrong or damaged - truncated by a copy, replaced by a re-run of the split,
written by a different backend - and importing it then produces tracks that silently disagree with the bundle.
This package adds the missing step: one core function that verifies the files on disk against what the bundle
claims and reports **every** problem it finds, so a later GUI action can show the whole list instead of one line at
a time. No CLI, no GUI, nothing calls it yet.
Existing code this package reuses (read it first, do not reimplement it): `loadStemBundle()` and the `StemBundle` /
`StemBundleEntry` types (`include/StemBundle.h`, `src/core/StemBundle.cpp` - note that `StemBundle` has **no**
sha256 member and that `loadStemBundle` returns `stems` **sorted by name**, not in file order); Qt's
`QJsonDocument`/`QJsonArray`/`QJsonObject`/`QJsonValue` (as `StemBundle.cpp` uses them), `QDir`/`QFileInfo`,
`QCryptographicHash` (QtCore, already a dependency - no new dependency). Test style:
`tests/src/core/StemBundleTest.cpp` (QtTest, `QTEST_GUILESS_MAIN`, fixtures in a `QTemporaryDir`).

Measured behaviour of `loadStemBundle()` on `main` (verify it in the code yourself):
- It rejects a stem whose file is not an existing regular file with `stem '<name>': missing file <abs>` and stops at
  the FIRST such stem - it reports only its first problem of any kind, and leaves `*error` unchanged on success.
- It sorts `bundle.stems` by name (`QString::operator<`, so `"Zeta"` before `"alpha"`) and sets `filePath` to
  `QFileInfo(path).absoluteDir().absoluteFilePath(file)` - the bundle file's own directory, whether `path` was given
  as an absolute or a relative path.
- Its messages repeat the `path` argument exactly as given (`cannot read stems.json` for a relative path), and print
  a non-integer `schema` through `QString::number(double)` (`unsupported schema 1.5 (want 1)`).

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/StemIntegrity.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_STEM_INTEGRITY_H`, GPL header like `include/StemBundle.h`. The header itself includes `<QString>`,
  `<vector>` and `"lmms_export.h"`.
- `src/core/StemIntegrity.cpp` (new) - the implementation. No GUI header may be included here.
- `src/core/CMakeLists.txt` - ONE added line `	core/StemIntegrity.cpp`, keeping that list in its existing sorted
  order. Add nothing else, change nothing else.
- `tests/src/core/StemIntegrityTest.cpp` (new) - QtTest class `StemIntegrityTest`,
  `QTEST_GUILESS_MAIN(StemIntegrityTest)`; every fixture written into a `QTemporaryDir` (never a fixed path).
- `tests/CMakeLists.txt` - ONE added line `	src/core/StemIntegrityTest.cpp`, keeping that list in its existing
  sorted order.
(+ `TASKS/WP-1018-verifystembundle-check-stem-files.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct StemIntegrityProblem
{
	int stemIndex = -1;
	QString stemName;
	QString message;
};

LMMS_EXPORT std::vector<StemIntegrityProblem> verifyStemBundle(const QString& path);

}
```
Plain data: exactly those three members, with those exact names and types, declared in exactly this order, and no
others; a default-constructed `StemIntegrityProblem` has `stemIndex` -1 and two empty strings. `path` is the path of
the bundle file (`stems.json`), used exactly as given (a relative path is allowed). Nothing is printed or logged by
either the struct or the function: no output stream (`cout`, `cerr`, `clog`, `stdout`, `stderr`, `printf`, `fprintf`,
`puts`, `fputs`) and no logging (`qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`,
`qCWarning`, `qCCritical`) in the new source files - the caller reports the list. The function writes, creates,
deletes and renames nothing.

### Step 1 - the bundle file
Call `loadStemBundle(path, &error)`. If it returns no bundle, return EXACTLY ONE `StemIntegrityProblem`:
`stemIndex` -1, `stemName` empty, `message` exactly the string `loadStemBundle` put in `error` (so a missing
bundle file gives `cannot read stems.json` with the path as given, a `"schema": 2` file gives
`unsupported schema 2 (want 1)`, a stem file that does not exist gives
`stem 'bass': missing file <abs>`). No stem file is opened in that case, and no other problem is reported.
Those strings come from `loadStemBundle`; do not re-implement or change them.

### Step 2 - which stems, in which order
A bundle file that loaded is read a second time with `QJsonDocument` (it is a few kB; `loadStemBundle` has no place
to keep `sha256`). The stems are then processed in the order of the JSON `"stems"` **array** - NOT the order of
`bundle.stems`, which `loadStemBundle` sorted by name. For element `i` (0-based):
- `stemIndex` is that array index `i`, `stemName` is that element's `"name"` as written in the file;
- the stem file is `<dir>/<file>` with `<dir>` = `QFileInfo(path).absoluteDir()` and `<file>` the element's `"file"`
  (`bundleDir.absoluteFilePath(file)`, the same formula `loadStemBundle` uses, so stems are found next to the bundle
  file even when `path` is relative);
- the values the file is checked against are the bundle's `sample_rate`, `channels` and `frames` as loaded by
  `loadStemBundle` (`bundle->sampleRate`, `bundle->channels`, `bundle->frames`).

### Step 3 - the shape of a stem WAV file, read without loading the audio
The file's sample rate, channel count and frame count come from its own RIFF/WAVE header - not from LMMS's sample
decoder (which up-mixes mono and needs the engine). Rules, all integers little-endian:
- The first 12 bytes must be `RIFF`, a 4-byte size (ignored), `WAVE`. Anything else - a shorter file, a text file, a
  zero-byte file, a `RIFF`…`AVI ` file whose chunks otherwise parse - is "not readable".
- From byte 12 the chunks are walked: a chunk is a 4-byte id, a 4-byte body size, and that many body bytes, padded
  so that the next chunk starts at `chunk start + 8 + size + (size & 1)` - a chunk with an odd body size is always
  followed by exactly one pad byte, so a 5-byte body occupies 6 bytes in the file. (A file that leaves out that pad
  byte in the middle is broken and lands the walk on the wrong byte; a pad byte missing at the very END of the file
  can never matter, because the walk has already stopped by then.) The walk stops as soon as both a usable `fmt `
  and a `data` chunk have been found; it also ends when the file ends or a chunk header or body does not fit in it.
  Only the 12-byte RIFF header, the 8-byte chunk headers and 16 body bytes of `fmt ` are read: chunk bodies are
  skipped by seeking, never read.
- `fmt `: a `fmt ` chunk is usable once its declared body size is at least 16 AND its first 16 body bytes are
  actually present in the file - the rest of its declared body does not have to be there (a `fmt ` declaring 40
  bytes of which only 20 are in the file is usable; one of which only 10 are, is not, and the walk ends there). A
  declared size below 16 is ignored and the walk continues. From its first 16 body bytes: channels = the 16-bit
  value at body offset 2, sample rate = the 32-bit value at body offset 4, bits per sample = the 16-bit value at
  body offset 14. The `audioFormat` value at body offset 0 is NOT checked: PCM, 32-bit float and
  `WAVE_FORMAT_EXTENSIBLE` all parse, and an extensible `fmt ` body (40 bytes) is read from its first 16 bytes like
  any other. The block-align FIELD stored at body offset 12 is NOT read either: it may say anything, the frame count
  uses the value computed below.
- `data`: its declared body size is the size of the audio data. The chunk counts as found once its 8-byte header has
  been read, whether or not that many body bytes fit in the file.
- The first usable `fmt ` and the first `data` chunk win: a second `fmt ` or a second `data` chunk is ignored, and so
  is any other chunk (`LIST`, `fact`, `bext`, ...) wherever it appears, before or between them.
- block align = `channels * bits per sample / 8` (integer arithmetic, as WAV defines it), and the file's frame count
  is `declared data size / block align`, rounded down. A block align of 0 (channels 0, or a bits-per-sample value
  below 8, which integer division also turns into 0) makes the header unreadable - it must never be used as a
  divisor.
- The frame count comes from the **declared** `data` size, not from the file's actual length: a file truncated below
  its declared data size still reports the frames its header declares (its digest then normally disagrees).
- The header is unreadable exactly when the walk ends without both a usable `fmt ` and a `data` chunk, or when the
  block align is 0: one problem for that stem, and it is checked no further - its sample rate, channels, frames and
  digest are not reported.
- A declared data size of 0 is readable: the frame count is 0 and is reported as such.

### Step 4 - the checks, in this order, with exactly these messages
For every stem of the `"stems"` array, in that order, `message` is one of the following, each as written (`<name>`
the element's `"name"`, `<abs>` the stem file path from step 2, every number printed as a plain decimal integer with
`QString::number`):
1. unreadable header (step 3): `stem '<name>': not a readable WAV file <abs>` - and nothing else for this stem.
2. `stem '<name>': sample_rate <file sample rate> != <bundle sample_rate>`
3. `stem '<name>': channels <file channels> != <bundle channels>`
4. `stem '<name>': frames <file frames> != <bundle frames>`
5. the digest: if the element has no `"sha256"`, or it is not a string, or it is the empty string, report
   `stem '<name>': invalid sha256` and do NOT read the file for a digest; otherwise hash the whole stem file and,
   when the digest differs from the `"sha256"` string, report
   `stem '<name>': sha256 <digest> != <the "sha256" string as written>`.
   The digest is printed exactly as `QCryptographicHash::Sha256` gives it: `result().toHex()`, lowercase hex, 64
   characters. The comparison against the `"sha256"` string is exact and case sensitive.
Checks 2, 3, 4 and 5 are independent: a stem whose sample rate, channels, frames and digest are all wrong yields
FOUR problems, in that order, next to each other. Do not stop at the first problem of a stem, and do not stop at the
first stem: every problem of every stem is in the returned vector, and the vector is empty when everything is
intact. Order within one stem is always 1 before 2 before 3 before 4 before 5; order across stems is the JSON array
order.

### Step 5 - how the stem files are read
A stem file is never read into memory whole. Hash it with `QCryptographicHash::addData( &file )` on the stem file's
own open `QFile` (Qt reads it in chunks itself) - seek to 0 first, because the header walk of step 3 left the
position somewhere inside the file. `readAll` is used for the bundle file only, never for a stem file - the check
counts `readAll` occurrences in the comment-free code of `src/core/StemIntegrity.cpp` and accepts at most one, so the
step-2 pass over the bundle file must be a single `readAll` call. Stem files are opened read-only. (A stem file that cannot be opened at all, or whose read fails, is out of scope here:
step 4.1's message is the one to report for it.)

### Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI action, no GUI, no widget, no change to `StemBundle`,
  `loadStemBundle`, `StemImport`, `SampleDecoder`, `Song` or any other existing class, and no change to
  `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the one added line each.
- Do not change `StemBundle` or add a sha256 field to it. `loadStemBundle` stays exactly as it is - its validation,
  its messages, its name sorting and its "first problem only" behaviour all stay.
- No decoding of audio, no resampling, no peak/rms/level checks, no check of `peak`/`rms`/other extra keys in
  `stems.json` (they may be present and are ignored), no fix-up or repair of files, no writing of any file, no
  network, no new dependency (QtCore only).
- Non-WAVE stem files (AIFF, FLAC, ...): not readable, reported by step 4.1. Behaviour for a stem file that is a
  symlink, a device or otherwise unreadable is out of scope.

### Your own test (named cases required)
`tests/src/core/StemIntegrityTest.cpp` must contain slots named exactly
`a_valid_bundle_reports_no_problems`,
`a_changed_stem_file_is_reported_with_both_hashes`,
`every_stem_is_reported_in_stems_array_order`,
`one_stem_reports_every_problem_in_the_fixed_order`,
`a_file_that_is_not_a_readable_wav_is_reported_once`,
`a_bundle_file_that_does_not_load_is_the_only_problem`,
and they must assert what their names say. Write the WAV fixtures yourself (a tiny WAV writer in the test is fine)
and compute the expected digests with `QCryptographicHash::hash`, not by copying a literal from this file. Cover at
least: TWO separate valid bundles that each give an empty result - (a) `channels` 2 with a 16-bit stereo stem, (b)
`channels` 1 with a mono 8-bit stem carrying an extra `LIST` chunk before `fmt `; a stem whose bytes changed giving
exactly the `sha256 <got> != <want>` line; three stems listed in an order that is NOT sorted by name all reported in
file order with `stemIndex` 0, 1, 2; one stem with all four problems in the fixed order; a stem file that is a text
file giving exactly one problem for that stem; and a `"schema": 2` bundle giving exactly one problem with `stemIndex`
-1 and `unsupported schema 2 (want 1)`.

## Acceptance criteria
- [ ] Two SEPARATE valid bundles each give an empty result, and one of them gives the same empty result when called
      a second time: (a) `channels` 2 with a 16-bit stereo WAV; (b) `channels` 1 with a mono 8-bit WAV that has an
      extra `LIST` chunk before `fmt `. (A single bundle cannot hold both stems and stay valid: `channels` is shared.)
      A third bundle claiming `channels` 2 and the stereo stem's rate and frames, holding both files, reports exactly
      the mono stem's three mismatch lines. Paste the test output.
- [ ] A stem whose bytes were rewritten after the bundle was written gives exactly
      `stem '<name>': sha256 <new digest> != <bundle digest>`, with `stemIndex` the array index and `stemName` the
      name, and no other problem for that stem.
- [ ] A bundle whose `"stems"` array is `[zeta, alpha, mid]` and whose three files all have the wrong frame count
      gives three problems in THAT order with `stemIndex` 0, 1, 2 - not sorted by name.
- [ ] One stem with the wrong sample rate, channels, frames and digest gives four problems in the order
      `sample_rate`, `channels`, `frames`, `sha256`; a bundle of three such stems gives twelve problems.
- [ ] A stem file that is a text file gives exactly one problem, `stem '<name>': not a readable WAV file <abs>`, and
      its digest is not reported; a stem with a `data` chunk of 0 gives `frames 0 != <frames>`, not that message.
- [ ] Shape boundaries: a 32-bit float stereo WAV of 1000 frames verifies against a bundle claiming 1000 frames (a
      16-bit assumption would claim 2000); a `WAVE_FORMAT_EXTENSIBLE` file with a 40-byte `fmt ` and an extra chunk
      after it parses; a `fmt ` chunk declaring exactly 15 body bytes is ignored (that stem gives the not-readable
      message) while one declaring exactly 16 is used; a file of fewer than 12 bytes and a `RIFF`/`WAVE` file with no
      chunks both give the not-readable message.
- [ ] Chunk walk details, each as stated in step 3: a `LIST` chunk of 5 body bytes plus its pad byte before `fmt `
      verifies clean, and an odd-sized `fmt ` as the file's LAST chunk without a pad byte verifies too; of a `fmt `
      declaring 40 body bytes, one with 20 of them present verifies while one with 10 present gives the not-readable
      message; a `data` header near the end of the file whose declared body does not fit still gives frames from that
      declared size; a stem whose `fmt ` block-align field contradicts `channels * bits / 8` still verifies clean (the
      field is never read); `channels` 0, and mono with 4 bits per sample, both give the not-readable message without
      crashing; a valid `fmt ` with no `data` chunk, and a `RIFF`…`AVI ` file with otherwise valid chunks, both give
      the not-readable message; two `fmt ` chunks with different sample rates use the FIRST one, and a `data` chunk
      followed by a second one uses the FIRST one.
- [ ] `"sha256"` written in upper case gives exactly one `stem '<name>': sha256 <lower digest> != <UPPER case>`
      problem (the comparison is case sensitive); a non-string `"sha256": 5` gives `invalid sha256`.
- [ ] Frames come from the declared `data` size: a WAV declaring 100 frames truncated to a shorter file, whose
      digest matches the truncated bytes, gives an empty result.
- [ ] A stem element with no `"sha256"` key, or with `"sha256": ""`, gives `stem '<name>': invalid sha256` and no
      digest problem; a relative bundle path like `sub/stems.json` is read with the stems next to it.
- [ ] A `"schema": 2` bundle gives exactly one problem with `stemIndex` -1, an empty `stemName` and message
      `unsupported schema 2 (want 1)`; a missing bundle file gives `cannot read <path as given>`.
- [ ] A large stem file (about 20 MB) verifies clean, and flipping one byte in its middle gives exactly the
      `sha256 ... != ...` problem.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `StemIntegrityTest`.

## Git
- Branch `wp-1018-verify-stem-bundle-files` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1018: verifyStemBundle - check stem files against their bundle`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1018-verifystembundle-check-stem-files.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1018-verify-stem-bundle-files` from the integration HEAD (`f60535eef`). Not pushed, not merged.

### Files (exactly the 5 + this task file)
`include/StemIntegrity.h`, `src/core/StemIntegrity.cpp` (new), `src/core/CMakeLists.txt` (one added line
`core/StemIntegrity.cpp`, between `core/StemImport.cpp` and `core/StemSplitJob.cpp`),
`tests/src/core/StemIntegrityTest.cpp` (new), `tests/CMakeLists.txt` (one added line
`src/core/StemIntegrityTest.cpp`, between `src/core/StemImportTest.cpp` and `src/core/StemResidualTest.cpp`).
Nothing else is touched - `git status --short` before committing:

```
$ git status --short
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1018-verifystembundle-check-stem-files.md
?? include/StemIntegrity.h
?? src/core/StemIntegrity.cpp
?? tests/src/core/StemIntegrityTest.cpp
```

`git diff` of the two CMake files is exactly the two added lines (no other hunk, order kept).

### Build + unit tests (real commands, real output)

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
```

The first run failed to compile **my test file only** (one slip: `QByteArray` indexed with `qsizetype`,
which this tree builds against Qt 5.15 where `QByteArray::operator[]` takes `int`) - the library part
compiled clean. Fixed in the test and rebuilt into the same dir:

```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1018-verifystembundle-check-stem-files/build/lzb.F246WW
exit=0
```

Warning-free: the whole build log contains no warning at all, including a third run that forced both new
translation units (and everything that includes the new header) to be recompiled from scratch:

```
$ touch include/StemIntegrity.h src/core/StemIntegrity.cpp tests/src/core/StemIntegrityTest.cpp
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1018-verifystembundle-check-stem-files/build/lzb.F246WW
exit=0
$ grep -ci "warning" "$B/lz_build.log"
0
```

Full suite (`ctest --output-on-failure -j 8`, run by the build tool):

```
20/23 Test #19: StemIntegrityTest ................   Passed    0.77 sec
...
100% tests passed, 0 tests failed out of 23

Total Test time (real) =  15.92 sec
```

The new test (25 cases + init/cleanup), after that forced recompile:

```
$ QT_QPA_PLATFORM=offscreen $B/tests/StemIntegrityTest
********* Start testing of StemIntegrityTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : StemIntegrityTest::initTestCase()
PASS   : StemIntegrityTest::a_valid_bundle_reports_no_problems()
PASS   : StemIntegrityTest::a_bundle_holding_both_files_reports_the_mono_stem_three_times()
PASS   : StemIntegrityTest::a_changed_stem_file_is_reported_with_both_hashes()
PASS   : StemIntegrityTest::every_stem_is_reported_in_stems_array_order()
PASS   : StemIntegrityTest::one_stem_reports_every_problem_in_the_fixed_order()
PASS   : StemIntegrityTest::three_stems_with_every_problem_give_twelve_problems()
PASS   : StemIntegrityTest::a_file_that_is_not_a_readable_wav_is_reported_once()
PASS   : StemIntegrityTest::a_data_chunk_of_zero_gives_a_frame_mismatch()
PASS   : StemIntegrityTest::a_bundle_file_that_does_not_load_is_the_only_problem()
PASS   : StemIntegrityTest::a_32_bit_float_stem_uses_its_own_block_align()
PASS   : StemIntegrityTest::a_wave_format_extensible_file_parses()
PASS   : StemIntegrityTest::a_fmt_chunk_shorter_than_16_bytes_is_ignored()
PASS   : StemIntegrityTest::odd_sized_chunks_are_padded_by_one_byte()
PASS   : StemIntegrityTest::a_fmt_body_may_be_shorter_than_it_declares()
PASS   : StemIntegrityTest::a_short_data_body_still_gives_its_declared_frame_count()
PASS   : StemIntegrityTest::the_block_align_field_of_fmt_is_not_read()
PASS   : StemIntegrityTest::a_zero_block_align_is_not_readable()
PASS   : StemIntegrityTest::a_file_without_a_data_chunk_is_not_readable()
PASS   : StemIntegrityTest::a_file_that_is_not_wave_is_not_readable()
PASS   : StemIntegrityTest::the_first_fmt_and_data_chunks_win()
PASS   : StemIntegrityTest::sha256_comparison_is_case_sensitive()
PASS   : StemIntegrityTest::a_stem_without_a_usable_sha256_string_is_reported_as_invalid()
PASS   : StemIntegrityTest::frames_come_from_the_declared_data_size()
PASS   : StemIntegrityTest::a_relative_bundle_path_is_read_with_the_stems_next_to_it()
PASS   : StemIntegrityTest::a_large_stem_file_verifies_and_one_flipped_byte_is_reported()
PASS   : StemIntegrityTest::cleanupTestCase()
Totals: 27 passed, 0 failed, 0 skipped, 0 blacklisted, 635ms
********* Finished testing of StemIntegrityTest *********
```

### Acceptance criteria - which case covers which, and what it asserts

| Criterion | Case | What is asserted |
| --- | --- | --- |
| two SEPARATE valid bundles empty, one twice | `a_valid_bundle_reports_no_problems` | (a) 16-bit stereo 44100/2/1000 → 0 problems, called again → 0; (b) mono 8-bit 22050/1/200 with a `LIST "INFOisra"` chunk before `fmt ` → 0 |
| third bundle holding both files → the mono stem's three lines | `a_bundle_holding_both_files_reports_the_mono_stem_three_times` | exactly 3 problems, all `stemIndex` 1 / `mono`: `channels 1 != 2`, `frames 4000 != 1000`, `sha256 <digest of mono> != <digest of stereo>` |
| rewritten stem bytes | `a_changed_stem_file_is_reported_with_both_hashes` | same file length, one audio byte flipped → exactly 1 problem, `stem 'drums': sha256 <new> != <written>` (both digests computed with `QCryptographicHash::hash`, never pasted) |
| `[zeta, alpha, mid]` not sorted | `every_stem_is_reported_in_stems_array_order` | 3 problems, `stemIndex` 0, 1, 2 with names zeta, alpha, mid (sorted-by-name would be alpha, mid, zeta) |
| four problems in the fixed order; twelve for three stems | `one_stem_reports_every_problem_in_the_fixed_order`, `three_stems_with_every_problem_give_twelve_problems` | order `sample_rate`, `channels`, `frames`, `sha256`; 12 problems = 4 per stem in stem order, each message compared exactly |
| text file → one problem, no digest | `a_file_that_is_not_a_readable_wav_is_reported_once` | 1 problem `stem 'notes': not a readable WAV file <abs>` (a valid second stem gives nothing); zero-byte file gives the same single line |
| `data ` of 0 | `a_data_chunk_of_zero_gives_a_frame_mismatch` | exactly 1 problem `stem 'silence': frames 0 != 100`, not the not-readable message |
| shape boundaries | `a_32_bit_float_stem_uses_its_own_block_align`, `a_wave_format_extensible_file_parses`, `a_fmt_chunk_shorter_than_16_bytes_is_ignored` | float32 stereo 1000 frames → 0 problems (the same file against a bundle claiming 2000 → `frames 1000 != 2000`); `0xFFFE` with a 40-byte `fmt ` + `fact` chunk → 0; declared 15 bytes → not readable, declared exactly 16 → 0 |
| chunk-walk details | `odd_sized_chunks_are_padded_by_one_byte`, `a_fmt_body_may_be_shorter_than_it_declares`, `a_short_data_body_still_gives_its_declared_frame_count`, `the_block_align_field_of_fmt_is_not_read`, `a_zero_block_align_is_not_readable`, `a_file_without_a_data_chunk_is_not_readable`, `a_file_that_is_not_wave_is_not_readable`, `the_first_fmt_and_data_chunks_win` | 5-byte `LIST` + pad before `fmt ` → 0; `fmt ` of 17 bytes as last chunk with no pad → 0; `fmt ` declared 40 with 20 present → 0, with 10 present → not readable; `data` declaring 4000 bytes with 8 in the file → frames 2000, 0 problems; block-align field 999 → 0; channels 0 and mono-4-bit → not readable (no crash, no divide); valid `fmt ` with no `data `, and 12-byte `RIFF`/`WAVE` with no chunks → not readable; `RIFF`…`AVI ` and a 4-byte file → not readable; second `fmt ` (8000 Hz) and second `data ` (2000 frames) both ignored → 0 |
| upper-case / non-string sha256 | `sha256_comparison_is_case_sensitive`, `a_stem_without_a_usable_sha256_string_is_reported_as_invalid` | upper-case claim → exactly 1 `sha256 <lower> != <UPPER>`; missing key, `""` and `"sha256": 5` → exactly 1 `invalid sha256` each, no digest line |
| frames from the declared `data ` size | `frames_come_from_the_declared_data_size` | declaring 200 data bytes (100 frames mono 16-bit) but truncated to 150 bytes, digest of the truncated bytes → 0 problems |
| relative bundle path | `a_relative_bundle_path_is_read_with_the_stems_next_to_it` | `QDir::setCurrent(dir)` then `verifyStemBundle("sub/stems.json")` → 0 problems |
| bundle that does not load | `a_bundle_file_that_does_not_load_is_the_only_problem` | `"schema": 2` (whose stem file is garbage) → exactly 1 problem, `stemIndex` -1, empty `stemName`, `unsupported schema 2 (want 1)`; missing file → `cannot read <abs as given>` and `cannot read no-such-dir/stems.json`; missing stem file → `stem 'bass': missing file <abs>`; default-constructed problem is `-1` / `""` / `""` |
| ~20 MB stem | `a_large_stem_file_verifies_and_one_flipped_byte_is_reported` | file asserted to be 20 000 044 bytes → 0 problems; one byte flipped at the middle → exactly 1 `sha256 <new> != <written>` |

The test fixtures are all written into a `QTemporaryDir`; the WAVs (including the extensible, odd-chunk,
truncated and float variants) are built byte by byte in the test, and every expected digest comes from
`QCryptographicHash::hash`, none copied from a literal.

### The tests bite (found a real bug before it shipped)
The first draft of the chunk walk accepted a second `fmt ` chunk while still looking for `data`, so a file
with `fmt `(44100) `fmt `(8000) `data` would have been checked against 8000 Hz. `the_first_fmt_and_data_chunks_win`
was written against the spec line "the first usable `fmt ` and the first `data` chunk win", and the walk now
ignores any later `fmt `/`data` (`!haveFormat &&` / `!haveData &&` guards in `src/core/StemIntegrity.cpp:119,133`).

### Invariants of the implementation (checked by grep, and by reading the code)
- Step 1 is exactly `loadStemBundle(path, &error)`; on failure it returns one problem carrying that
  message verbatim, with `stemIndex` -1 and an empty name - its validation, messages, name sorting and
  first-problem-only behaviour are untouched, and no stem file is opened (`StemBundle.cpp` unchanged).
- Order comes from re-reading the bundle's `"stems"` array with `QJsonDocument`, not from
  `bundle.stems` (which is sorted by name); paths are `QFileInfo(path).absoluteDir().absoluteFilePath(file)`.
- Header only, no decoding: 12-byte RIFF header + 8-byte chunk headers + 16 `fmt ` body bytes; bodies are
  skipped by seeking. Frames = declared `data ` size / (`channels * bits / 8`), integer division, block
  align 0 → unreadable (never a divisor). The stored block-align field is never read.
- Stem files are never read whole: exactly one `readAll` in the comment-free code of
  `src/core/StemIntegrity.cpp` - the one for the bundle file; hashing uses
  `QCryptographicHash::addData(&file)` on the same `QFile` after `file.seek(0)`.
- Nothing is printed or logged, nothing is written:
  `grep -n "cout\|cerr\|clog\|stdout\|stderr\|printf\|fprintf\|puts\|fputs\|qDebug\|qInfo\|qWarning\|qCritical\|qFatal\|qCDebug\|qCInfo\|qCWarning\|qCCritical" include/StemIntegrity.h src/core/StemIntegrity.cpp`
  → no match; `grep -n "QIODevice::" src/core/StemIntegrity.cpp` → the only two opens are
  `QIODevice::ReadOnly`. QtCore only, no new dependency, no network.

### Notes for the reviewer
- Nothing calls `verifyStemBundle()` yet, as specified: no CLI action, no GUI, no caller.
- Two decisions the spec left open, resolved conservatively and documented in the code: a stem element's
  `"name"`/`"file"` are taken as `loadStemBundle` validated them (it rejects anything else first), and if
  the second read of the bundle file were somehow to fail (the same file `loadStemBundle` just parsed),
  the function returns no problems rather than inventing a message `loadStemBundle` does not own.
- No `PROPOSE:` notes - nothing outside the 5 files needed to change.
