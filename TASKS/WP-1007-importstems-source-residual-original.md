---
id: WP-1007
title: importstems --source - a residual track and a muted original-mix track, so the import replays the source
phase: A
status: ready
depends_on: [WP-1003, WP-1004, WP-1006]
estimate_agent_hours: 1.0
human_review: none
touches: [include/StemImport.h, src/core/StemImport.cpp, src/core/main.cpp, tests/src/core/StemResidualTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`lmms importstems <json> <out> [--bpm N]` (on `main`) makes a project out of an AI stem bundle: one sample track per
stem, each on its own mixer channel. The stems never replay the song they came from - the split leaves a difference
between the source and the sum of its stems. The spike (`dz/tools/stems_to_lmms.py`, read it for the idea, do not call
it) fixed that with two extra tracks: a **residual** = `source - sum(stems)`, which closes the gap, and the **original
mix** as a muted reference track for A/B against the stems. This package ports both into LMMS's own import, as
`lmms importstems ... --source <wav>`.
Existing code this package reuses (read it first, do not reimplement it): `addStemTracks()` and the channel-before-
track rule in `src/core/StemImport.cpp`; `loadStemBundle()` (`include/StemBundle.h`); the `importstems` action in
`src/core/main.cpp` (first pass sets `coreOnly`, second pass parses the arguments, then a block runs
`Engine::init(true)`, does the work, tears the engine down and returns without the event loop); `SampleBuffer::fromFile`
(`include/SampleBuffer.h` - LMMS's own sample decoder, which is what the sample clips will later load, so it is the
right thing to subtract); libsndfile (`<sndfile.h>`) - already a required LMMS dependency (used by
`src/core/SampleDecoder.cpp`), not a new one, for writing the residual WAV. Test style:
`tests/src/core/StemImportTest.cpp` and `tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in
`initTestCase`, `Engine::destroy()` in `cleanupTestCase`).

Verified pitfalls (measured on this fork, all of them bite here):
- `SampleBuffer::fromFile` falls back to the DrumSynth decoder, which calls `Engine::audioEngine()`: reading samples
  before `Engine::init(true)` crashes the process. Read the source and stems only after the engine is up.
- `SampleBuffer::fromFile` always decodes to **stereo** (mono is upmixed), so the residual is stereo too.
- A render of sample tracks never nulls against a raw file over the whole file: LMMS fades the start and the end of
  every clip (measured: a single clip against its own WAV is only -25 dB; our import's render is -23 dB against the
  source). Strictly inside the clips the sum is exact (-79 dB). Do not chase a whole-file -50 dB; it is not reachable
  without touching `SampleClip`.
- Sample-track renders are not repeatable: about 2 of 5 renders of the same project start a fraction of a sample off.
  Compare audio with a tolerance and never let one render decide.
- A relative `<out>` makes LMMS store the residual clip project-relatively (`rel_residual.wav`), and LMMS resolves such
  a path against the directory it runs in ("Sample not found" from elsewhere). That is LMMS's own path handling; do not
  work around it.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/StemImport.h` - the two functions below (after `addStemTracks`).
- `src/core/StemImport.cpp` - their implementation.
- `src/core/main.cpp` - the `--source` option of the `importstems` action.
- `tests/src/core/StemResidualTest.cpp` (new) - QtTest class `StemResidualTest`, `QTEST_GUILESS_MAIN(StemResidualTest)`;
  WAV fixtures written into a `QTemporaryDir` (never fixed paths; a small 16-bit PCM WAV writer in the test is fine).
- `tests/CMakeLists.txt` - ONE added line `	src/core/StemResidualTest.cpp` directly after `	src/core/StemImportTest.cpp`.
(+ `TASKS/WP-1007-importstems-source-residual-original.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {
LMMS_EXPORT bool writeStemResidual(const StemBundle& bundle,
	const QString& sourceFilePath, const QString& residualFilePath,
	QString* error = nullptr);
LMMS_EXPORT int addResidualAndOriginalTracks(const QString& residualFilePath,
	const QString& originalMixFilePath, Song* song);
}
```

`writeStemResidual` needs an initialized engine and writes `source - sum(stems)`, sample by sample, per channel.
- Read every file with `SampleBuffer::fromFile` - that is what the clips load later, so what you subtract is what
  plays back. All decoded files are stereo; the residual is written as a **stereo, 32-bit float (IEEE, format tag 3)
  WAV** with the source's sample rate and the source's frame count, both read from the decoded source file and never
  hardcoded: a 48000 Hz source with 48000 Hz stems gives a 48000 Hz residual of the same frame count, and a stem is
  compared against the source's own rate, not against 44100.
- Subtract as it is: no residual sample is clamped to [-1, 1], so a source sample of +0.9 and a stem sample of -0.9
  give a residual sample of +1.8.
- An empty `bundle.stems` writes a residual equal to the source.
- Check in THIS order, and on the first failure set `*error` (when not null) to exactly the message shown and return
  false without having written anything (`<...>` is the path as given). `error` may be null: the same failure then only
  shows in the return value, and must not crash.
  1. `residual file <residualFilePath> already exists` - when `residualFilePath` already exists, whether it is a file
     or a directory: an existing file is never overwritten, and this is checked before anything is read.
  2. `cannot read source file <sourceFilePath>` - when the source cannot be decoded or decodes to no samples (missing
     file, directory, not audio). The source is read before any stem, so a source problem wins over any stem problem.
  3. then ONE stem at a time in bundle order - all three checks of stem 1 before stem 2 is looked at:
     - `cannot read stem file <stem filePath>`; then
     - `stem <stem name> has sample rate <a> Hz, the source has <b> Hz` (the rates as read from the files, e.g.
       `stem keys has sample rate 48000 Hz, the source has 44100 Hz`) - before the frame count, so a stem with both
       wrong gives the rate message; then
     - `stem <stem name> has <a> frames, the source has <b> frames` (e.g.
       `stem drums has 44100 frames, the source has 88200 frames`) - so an early stem's frame count wins over a later
       stem being undecodable.
  4. `cannot write residual file <residualFilePath>` - when the file cannot be created (e.g. its directory does not
     exist). Every stem check comes before the output file is opened, so a bad stem is reported even when the residual
     path could not be written at all.
- Return true once the file was written.

`addResidualAndOriginalTracks` needs an initialized engine and appends to `song`, after its existing tracks, in THIS
order: first a sample track named exactly `residual` that is NOT muted, then a sample track named exactly
`original mix` that IS muted. Each one gets a new mixer channel named after the track with the default routing
`createChannel()` gives it, and exactly one sample clip at position 0 loaded with the given file, keeping auto-resize
(`getAutoResize()` still true on both clips, which is what makes each length the sample's length). Existing tracks and
channels are not changed. Return 2.

### Command line
```
lmms importstems <json> <out> [--bpm N] [--source WAV]
```
- `--bpm N` and `--source <wav>` are the options after `<out>`: each optional, each given at most once, in either
  order, and each with its value; anything else after `<out>` ends option parsing (unspecified). Every argument error
  is reported before the bundle or the source is read.
- `--source` with no following argument: `usageError("No source file specified")` (`usageError` prints `<message>.`, so
  what the user sees is `No source file specified.`).
- `--bpm` keeps the value error `importstems` already has for it: a missing value (`--bpm` as the last argument), a
  value that is not an integer (`--bpm 98x`) or one outside 10..999 (`--bpm 1000`) each print
  `Invalid BPM (10-999).`.
- Everything already specified for `importstems` stays exactly as it is: the same argument errors in the same order,
  `loadStemBundle` before `Engine::init` - a rejected bundle still prints `Could not import <json>: <error>`, and that
  bundle error wins over an unusable source FILE, but not over an option whose value is missing: with a bad
  `stems.json` and a trailing `--source` without a value the user still sees `No source file specified.`, because the
  argument errors come first - the tempo set before tracks are added, the stem tracks first,
  and the single success line `Imported <n> stems into <out>` where `<n>` is the number of stems in the bundle (NOT
  counting the two tracks `--source` adds). Exit 0 on success, 1 on any error, and no project file is written on any
  error.
- With `--source`, after `addStemTracks` and before the project is saved:
  1. the residual file path is `<out>` as given with its final `.mmp`/`.mmpz` removed and `_residual.wav` appended
     (so `/tmp/p.mmp` gives `/tmp/p_residual.wav`, and `rel.mmpz` gives `rel_residual.wav`);
  2. `writeStemResidual(<bundle>, <source as given>, <that path>, &error)`; on false print exactly
     `Could not add source mix: <error>` on stderr - that WHOLE line, so `<error>` never stands on its own and never
     under another prefix - and exit 1: the project is NOT saved and the residual file is NOT written;
  3. `addResidualAndOriginalTracks(<that path>, <source as given>, song)`.
- `--source` absent: behaviour is exactly as before - three stems give three tracks and no residual file is written.
- `lmms --help` lists the action directly ABOVE the `resave` line, exactly this line, with its two leading spaces and
  two spaces before `Make`:
```
  importstems <json> <out> [--bpm N] [--source WAV]  Make project <out> from stem bundle <json>
```

### Behaviour the check relies on
- With `--source`, the saved project has five sample tracks in this order: the stems (bundle order), then `residual`,
  then `original mix`; only `original mix` has `muted="1"`. Each of the five is on its own non-zero mixer channel named
  after the track, and each has exactly one clip at position 0 that kept auto-resize; the residual clip points at
  `<out stem>_residual.wav` and the original-mix clip at the `--source` file.
- The residual WAV equals `source - sum(stems)` sample-exactly (the fixture is 16-bit PCM, so float arithmetic on it is
  exact), is stereo float at the source's rate and length - both from the file, so a 48000 Hz source with 48000 Hz
  stems gives a 48000 Hz residual - and sits next to the project.
- Rendering such a project sounds like the source: inside the clips (LMMS fades clip edges, see pitfalls) it is within
  -50 dB of the source - measured -79 dB - while the same import without `--source` is only -5 dB off. Both numbers are
  measured over the frames 0.10 s..1.80 s of a 2 s fixture, strictly inside the clips: over the WHOLE file not even a
  correct import gets near -50 dB, so nothing is ever compared file-against-file there.

## Acceptance criteria
- [ ] A 3-stem bundle plus a source WAV that is NOT the sum of its stems imports with
      `lmms importstems <json> <out> --bpm 98 --source <src.wav>`: prints the single line
      `Imported 3 stems into <out>`, exit 0; writes `<out stem>_residual.wav` next to the project; the project has the
      five tracks in the order above, with only `original mix` muted, each on its own named channel. Paste the commands
      and the XML of the five tracks.
- [ ] The residual WAV is a stereo 32-bit float WAV at the source's sample rate and frame count and equals
      `source - sum(stems)` (paste a check that reads it back, sample by sample).
- [ ] `lmms render` of that project is within -50 dB of the source over the part of the file past the first 0.1 s and
      before 1.8 s (best of several renders; measured -79 dB), and the same import WITHOUT `--source` is only about
      -5 dB off there (paste both numbers).
- [ ] `--source` with no value exits 1 with `No source file specified.`
- [ ] Every `writeStemResidual` error case above exits 1 with its WHOLE line `Could not add source mix: <error>` on
      stderr and writes no project: a missing source; a source that is a directory; a source that is not audio; a stem
      file that is not audio; a stem at another sample rate; a stem with another frame count; the residual file already
      existing (and it keeps its old content); a residual path that cannot be written. Paste the exact stderr of at
      least three of them.
- [ ] The order rules hold, each with the message named above: an existing residual path (file AND directory) before
      anything is read; the source before any stem; one stem at a time (an early stem's wrong frame count beats a later
      stem that is not audio); rate before frame count; the stems before the output is opened (a bad stem beats
      `cannot write residual file`). A failing call with `error == nullptr` returns false and writes nothing. Paste the
      commands and their stderr.
- [ ] A 48000 Hz source with 48000 Hz stems imports with `--source` into a 48000 Hz residual of the same frame count
      and exact samples; source +0.9 minus stem -0.9 gives +1.8 in the residual (not clamped). Paste both.
- [ ] Argument errors still come first and `--bpm` keeps its own: `--bpm 9 --source <bad>`, `--bpm` with no value,
      `--bpm 98x` and `--bpm 1000` each print `Invalid BPM (10-999).`; `importstems <bad.json> <out> --source` (no
      value) prints `No source file specified.`; and a bad `stems.json` with a usable `--source <path>` reports the
      bundle error, not a source error. Paste them.
- [ ] `--source` before `--bpm` works the same; run from the directory holding the bundle,
      `lmms importstems bundle/stems.json rel.mmp --source bundle/source.wav` prints `Imported 3 stems into rel.mmp`,
      puts `rel_residual.wav` next to the project and renders back to the source when rendered from the project's own
      directory; `.mmpz` output works.
- [ ] `lmms --help` shows the new line above `resave`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `StemResidualTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no GUI, no `StemBundle`, `Song`, `Track`, `SampleClip`, `SampleBuffer` or
  `Mixer` changes, no other `main.cpp` action.
- No change to `SampleClip`'s edge fades, no tempo/BPM detection, no reading of a source path out of `stems.json`,
  no option other than `--bpm` and `--source`, no "delete the residual file" behaviour.
- Do not change what `importstems` does when `--source` is absent.

## Git
- Branch `wp-1007-importstems-source-residual` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1007: importstems --source - residual and muted original-mix tracks`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1007-importstems-source-residual-original.md` with
  the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1007-importstems-source-residual` (from the integration base HEAD `7a7f645a1`), one commit
`WP-1007: importstems --source - residual and muted original-mix tracks`. Not pushed, not merged.
Files touched: exactly the five of the spec plus this task file (`git diff --cached --stat` below).

## What changed
- `include/StemImport.h` - two new declarations next to `addStemTracks`: `writeStemResidual(bundle, source,
  residualPath, error)` and `addResidualAndOriginalTracks(residualPath, originalMixPath, song)`; `#include <QString>`
  added. `addStemTracks` itself is untouched in behaviour.
- `src/core/StemImport.cpp` - the track-adding body of `addStemTracks` moved into an anonymous-namespace helper
  `addSampleTrackWithOwnChannel(name, file, song)` (channel first, then track, then the auto-resize clip at
  position 0), which all three functions now use; `writeStemResidual` decodes source and stems through
  `SampleBuffer::fromFile`, subtracts every stem from the source with no clamping, and writes a stereo 32-bit float
  WAV at the source's rate and frame count through `sf_open_fd`/`sf_writef_float` (the `AudioFileWave` way),
  removing the file and reporting `cannot write residual file <path>` if the write comes up short;
  `addResidualAndOriginalTracks` adds `residual` unmuted and `original mix` muted and returns 2.
  Check order is exactly the spec's: existing residual path, source, then each stem in bundle order
  (readable -> rate -> frame count), and the output file last.
- `src/core/main.cpp` - help line now `importstems <json> <out> [--bpm N] [--source WAV]`; the single `--bpm`
  lookup after `<out>` became a loop so `--bpm` and `--source` take values in either order and an unknown token ends
  the option list; `--source` with no value gives `usageError("No source file specified")`. After `addStemTracks`,
  a non-empty `--source` computes `<out stem>_residual.wav` (next to the project), calls `writeStemResidual` and on
  success `addResidualAndOriginalTracks`; on failure it prints `Could not add source mix: <error>` on stderr, saves
  nothing and returns `EXIT_FAILURE`. The bundle is still read before `Engine::init(true)`, and the tempo is still
  set before any track is added, so the new clips get the same `--bpm` tick lengths as the stems.
- `tests/src/core/StemResidualTest.cpp` (new, 14 QtTest functions) + one line in `tests/CMakeLists.txt`.

### Build and unit tests (final tree)

```
$ B=$(bash <kit>/agent-build-kit/loop/tools/lz_build.sh <repo> --test --out <build> | tail -1)
<build>
$ grep -c "warning:" <build>/lz_build.log
0
$ grep "tests passed" <build>/lz_build.log
100% tests passed, 0 tests failed out of 15
```

All 15 ctest executables, `StemResidualTest` new:

```
10/15 Test #13: StemResidualTest .................   Passed    0.59 sec
...
100% tests passed, 0 tests failed out of 15
```

`$B/tests/StemResidualTest` (14 functions):

```
PASS   : StemResidualTest::initTestCase()
PASS   : StemResidualTest::residualIsSourceMinusStems()
PASS   : StemResidualTest::monoFixturesGiveStereoResidual()
PASS   : StemResidualTest::emptyBundleCopiesSource()
PASS   : StemResidualTest::residualIsNotClamped()
PASS   : StemResidualTest::residualKeepsTheSourceRate()
PASS   : StemResidualTest::addsResidualAndMutedOriginalMix()
PASS   : StemResidualTest::neverOverwritesAnExistingResidual()
PASS   : StemResidualTest::sourceProblems()
PASS   : StemResidualTest::stemProblems()
PASS   : StemResidualTest::checkOrder()
PASS   : StemResidualTest::unwritableResidualPath()
PASS   : StemResidualTest::failureWithoutAnErrorPointer()
PASS   : StemResidualTest::cleanupTestCase()
Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 469ms
```

### How the CLI checks were run

Everything ran in a scratch directory `<tmp>` (outside the repo) with `export QT_QPA_PLATFORM=offscreen`.
Fixtures: 2 s, stereo, 16-bit PCM (`source = sum(stems) + extra`, `extra` a real second half of the mix, so the
stems alone sit a few dB off the source) - `make_fixtures.py` writes `<tmp>/run/bundle/{stems.json,drums.wav,
bass.wav,keys.wav,source.wav}`: 88200 frames at 44100 Hz. The reading/verifying helpers (`wavio.py`,
`check_residual.py`, `db.py`, `show_tracks.py`, `errors.sh`, `misc.sh`) are stdlib-only python/bash kept in
`<tmp>` - the spec allows no files beyond the five, so they are NOT committed. The dB comparison reads the WAVs
with its own header parser, so nothing in the checks depends on libsndfile or on the code under test.

### [x] 3-stem bundle + a source that is not the sum of its stems

```
$ python3 -I make_fixtures.py run 44100
fixtures in run/bundle: 88200 frames at 44100 Hz, stereo 16-bit PCM
$ $B/lmms importstems run/bundle/stems.json run/proj.mmp --bpm 98 --source run/bundle/source.wav
Imported 3 stems into run/proj.mmp
exit=0
$ ls -l run/
-rw-rw-r-- 1 ... 5207 proj.mmp
-rw-rw-r-- 1 ... 705688 proj_residual.wav
```

Single line on stdout, exit 0, `<out stem>_residual.wav` next to the project. The five tracks and the six mixer
channels, verbatim from `proj.mmp` (`mixch` matches a channel named after the track, one send to master each):

```xml
<track type="2" muted="0" name="bass" solo="0" mutedBeforeSolo="0">
  <sampletrack vol="100" pan="0" mixch="1"><fxchain numofeffects="0" enabled="0" /></sampletrack>
  <sampleclip muted="0" autoresize="1" pos="0" src="<tmp>/run/bundle/bass.wav" sample_rate="44100" off="0" len="156" />
</track>
<track type="2" muted="0" name="drums" solo="0" mutedBeforeSolo="0">
  <sampletrack vol="100" pan="0" mixch="2"><fxchain numofeffects="0" enabled="0" /></sampletrack>
  <sampleclip muted="0" autoresize="1" pos="0" src="<tmp>/run/bundle/drums.wav" sample_rate="44100" off="0" len="156" />
</track>
<track type="2" muted="0" name="keys" solo="0" mutedBeforeSolo="0">
  <sampletrack vol="100" pan="0" mixch="3"><fxchain numofeffects="0" enabled="0" /></sampletrack>
  <sampleclip muted="0" autoresize="1" pos="0" src="<tmp>/run/bundle/keys.wav" sample_rate="44100" off="0" len="156" />
</track>
<track type="2" muted="0" name="residual" solo="0" mutedBeforeSolo="0">
  <sampletrack vol="100" pan="0" mixch="4"><fxchain numofeffects="0" enabled="0" /></sampletrack>
  <sampleclip muted="0" autoresize="1" pos="0" src="run/proj_residual.wav" sample_rate="44100" off="0" len="156" />
</track>
<track type="2" muted="1" name="original mix" solo="0" mutedBeforeSolo="0">
  <sampletrack vol="100" pan="0" mixch="5"><fxchain numofeffects="0" enabled="0" /></sampletrack>
  <sampleclip muted="0" autoresize="1" pos="0" src="run/bundle/source.wav" sample_rate="44100" off="0" len="156" />
</track>
```

```
mixerchannel num=0 name="Master"  (no sends)
mixerchannel num=1 name="bass"         <send channel="0" amount="1" />
mixerchannel num=2 name="drums"        <send channel="0" amount="1" />
mixerchannel num=3 name="keys"         <send channel="0" amount="1" />
mixerchannel num=4 name="residual"     <send channel="0" amount="1" />
mixerchannel num=5 name="original mix" <send channel="0" amount="1" />
```

Stems in bundle order, then `residual` (`muted="0"`), then `original mix` (`muted="1"`); five tracks, each with
exactly one clip at `pos="0"`, `autoresize="1"` (so `len="156"` ticks = the sample length at 98 BPM), residual clip
at `proj_residual.wav`, original-mix clip at the `--source` file.

### [x] The residual WAV: stereo 32-bit float, source's rate and frame count, `source - sum(stems)`

```
$ python3 -I check_residual.py run/proj_residual.wav run/bundle/source.wav \
      run/bundle/drums.wav run/bundle/bass.wav run/bundle/keys.wav
source   : tag=1 ch=2 rate=44100 bits=16 frames=88200
residual : tag=3 ch=2 rate=44100 bits=32 frames=88200 (data chunk 705600 bytes, file 705688 bytes)
stem     : drums.wav tag=1 ch=2 rate=44100 bits=16 frames=88200
stem     : bass.wav tag=1 ch=2 rate=44100 bits=16 frames=88200
stem     : keys.wav tag=1 ch=2 rate=44100 bits=16 frames=88200
compared 176400 samples: 176400 exactly equal, worst |residual-(source-sum stems)| = 0.000e+00
largest |residual| = 0.287476, largest |expected| = 0.287476
OK: residual == source - sum(stems), sample exact, stereo float at the source's rate and length
```

`check_residual.py` reads the residual's own `fmt`/`data` chunks (format tag 3 = IEEE float, 2 channels, 32 bits),
computes `source - sum(stems)` from the 16-bit fixtures itself and compares all 176400 samples; all equal, worst
difference exactly 0. In the unit test the same comparison is `QCOMPARE` per sample
(`StemResidualTest::residualIsSourceMinusStems`), plus `emptyBundleCopiesSource` (empty bundle -> the source) and
`monoFixturesGiveStereoResidual` (mono fixtures -> stereo residual, both channels the same difference).

### [x] The render sounds like the source

Five renders of each project, compared over frames 0.10 s..1.80 s of the 2 s fixture (strictly inside the clips,
best alignment over start offsets 0..16 samples; all five renders of a project came out identical):

```
$ for i in 1 2 3 4 5; do $B/lmms render run/proj.mmp -f wav -o run/render$i.wav; \
                         $B/lmms render run/proj_nosrc.mmp -f wav -o run/nosrc_render$i.wav; done
$ python3 -I db.py run/render{1..5}.wav run/bundle/source.wav
  render1.wav:   -78.5 dB vs the source (best at 1 samples late, 44100 Hz, 2 ch, window 0.1-1.8 s)
  render2.wav:   -78.5 dB ... (identical for all five)
best of 5 renders: -78.5 dB
$ python3 -I db.py run/nosrc_render{1..5}.wav run/bundle/source.wav
  nosrc_render1.wav:    -5.1 dB vs the source (best at 1 samples late, 44100 Hz, 2 ch, window 0.1-1.8 s)
  ... (identical for all five)
best of 5 renders: -5.1 dB
```

With `--source`: **-78.5 dB** (criterion: within -50 dB). Same import without `--source`: **-5.1 dB**. Over the
whole file not even the correct import gets near -50 dB, as the pitfalls say:
`db.py --window 0.0 2.0 run/render1.wav run/bundle/source.wav` -> -25.1 dB.

### [x] `--source` with no value

```
$ $B/lmms importstems err/bundle/stems.json err/novalue.mmp --source
(no output on stdout)
No source file specified.

Try "<build>/lmms --help" for more information.

exit=1
```

### [x] Every `writeStemResidual` error case (exit 1, whole line on stderr, nothing written)

Full script `<tmp>/errors.sh`; each block is the command, `exit=`, then stderr only. No project file was written by
any of them (`ls err/*.mmp` -> `No such file or directory`), and no residual file either.

```
### $B/lmms importstems err/bundle/stems.json err/miss.mmp --source err/bundle/nope.wav
exit=1
Could not add source mix: cannot read source file err/bundle/nope.wav

### $B/lmms importstems err/bundle/stems.json err/dir.mmp --source err/bundle
exit=1
Could not add source mix: cannot read source file err/bundle

### $B/lmms importstems err/bundle/stems.json err/notaudio.mmp --source err/notaudio.txt
exit=1
Could not add source mix: cannot read source file err/notaudio.txt

### $B/lmms importstems err/bundle/stems.json err/stemtext.mmp --source err/bundle/source.wav
exit=1
Could not add source mix: cannot read stem file <tmp>/err/bundle/drums.wav

### $B/lmms importstems err/bundle/stems.json err/stemrate.mmp --source err/bundle/source.wav
exit=1
Could not add source mix: stem drums has sample rate 48000 Hz, the source has 44100 Hz

### $B/lmms importstems err/bundle/stems.json err/stemframes.mmp --source err/bundle/source.wav
exit=1
Could not add source mix: stem drums has 44100 frames, the source has 88200 frames

### $B/lmms importstems err/bundle/stems.json err/exists.mmp --source err/bundle/source.wav
exit=1
Could not add source mix: residual file err/exists_residual.wav already exists
content of err/exists_residual.wav: old content, must survive

### $B/lmms importstems err/bundle/stems.json err/no_such_dir/out.mmp --source err/bundle/source.wav
exit=1
Could not add source mix: cannot write residual file err/no_such_dir/out_residual.wav
```

(The lines `Failed to load sample at path ...` from LMMS's own sample loader also appear on stderr for the
unreadable-file cases; the `Could not add source mix: <error>` line is the whole line as specified.)
The same cases with exact message strings, plus `error == nullptr`, are unit-tested:
`sourceProblems` (missing file, directory, not audio), `stemProblems` (not audio, wrong rate, wrong frame count),
`neverOverwritesAnExistingResidual` (file keeps its bytes; directory), `unwritableResidualPath`,
`failureWithoutAnErrorPointer` (returns false, writes nothing, keeps an existing file).

### [x] The order rules

Unit test `StemResidualTest::checkOrder` (passes, see above): existing residual path before anything is read
(file AND directory, `neverOverwritesAnExistingResidual`; the existing file wins even over an unreadable source),
source before any stem (`sourceProblems` uses a bundle whose stem is unreadable too - the source message wins),
one stem at a time (drums' frame-count error wins over a later keys stem that is not audio), rate before frame
count (a stem with both wrong gives the rate message), stems before the output is opened (the same bad bundle
against `no_such_directory/out_residual.wav` gives the frame-count message, not `cannot write residual file`).
On the command line the two order rules that are easiest to see are the last two blocks quoted above:
`stemframes` (drums' frame count beats keys being text) and `exists` (the existing residual beats everything).

### [x] 48000 Hz, and no clamping

```
$ python3 -I make_fixtures.py run48 48000
fixtures in run48/bundle: 96000 frames at 48000 Hz, stereo 16-bit PCM
$ $B/lmms importstems run48/bundle/stems.json run48/proj48.mmp --source run48/bundle/source.wav --bpm 98
Imported 3 stems into run48/proj48.mmp
$ python3 -I check_residual.py run48/proj48_residual.wav run48/bundle/source.wav \
      run48/bundle/{drums,bass,keys}.wav
source   : tag=1 ch=2 rate=48000 bits=16 frames=96000
residual : tag=3 ch=2 rate=48000 bits=32 frames=96000 (data chunk 768000 bytes, file 768088 bytes)
compared 192000 samples: 192000 exactly equal, worst |residual-(source-sum stems)| = 0.000e+00
```

A 48000 Hz source with 48000 Hz stems (the stems are compared against the source's rate, not against 44100) gives a
48000 Hz residual of 96000 frames, sample exact.

```
$ python3 -I make_noclamp.py runnc       # source = +0.9 everywhere, stem keys = -0.9 everywhere
$ $B/lmms importstems runnc/bundle/stems.json runnc/nc.mmp --source runnc/bundle/source.wav
Imported 1 stems into runnc/nc.mmp
residual: tag=3 ch=2 rate=44100 bits=32 frames=44100
first 4 residual samples: [1.799927, 1.799927, 1.799927, 1.799927] | largest |sample| = 1.799927
OK: +0.9 - (-0.9) = +1.8 in the residual, not clamped to 1.0
```

(+1.8000 - 0.9 and -0.9 quantized to 16-bit are +/-0.900024, so the residual is 1.80005; nothing is clamped.
Unit test `residualIsNotClamped` asserts every residual sample equals `2 * 29490/32768` and is > 1.7.)

### [x] Argument errors still come first, `--bpm` keeps its own

```
$ $B/lmms importstems err/bundle/stems.json err/bpm1.mmp --bpm 9 --source err/bundle/nope.wav
Invalid BPM (10-999).          exit=1
$ $B/lmms importstems err/bundle/stems.json err/bpm2.mmp --bpm
Invalid BPM (10-999).          exit=1
$ $B/lmms importstems err/bundle/stems.json err/bpm3.mmp --bpm 98x --source err/bundle/source.wav
Invalid BPM (10-999).          exit=1
$ $B/lmms importstems err/bundle/stems.json err/bpm4.mmp --bpm 1000 --source err/bundle/source.wav
Invalid BPM (10-999).          exit=1
$ $B/lmms importstems err/bad.json err/badjson2.mmp --source      # bad json AND --source with no value
No source file specified.      exit=1
$ printf '{"schema": 2}\n' > err/bad.json
$ $B/lmms importstems err/bad.json err/badjson.mmp --source err/bundle/nope.wav
Could not import err/bad.json: unsupported schema 2 (want 1)      exit=1
```

The bundle error wins over an unusable source FILE (last block: the source does not exist either), but not over a
missing option value (fifth block).

### [x] `--source` before `--bpm`, relative out, relative run, `.mmpz`

```
$ $B/lmms importstems run/bundle/stems.json run/rev.mmp --source run/bundle/source.wav --bpm 98
Imported 3 stems into run/rev.mmp
project run/rev.mmp: version=31 bpm=98   ... five tracks, only 'original mix' muted
```

```
$ cd <tmp>/runrel          # the directory holding the bundle
$ $B/lmms importstems bundle/stems.json rel.mmp --source bundle/source.wav
Imported 3 stems into rel.mmp
$ ls -l rel.mmp rel_residual.wav
-rw-rw-r-- 1 ... 5208 rel.mmp
-rw-rw-r-- 1 ... 705688 rel_residual.wav
$ $B/lmms render rel.mmp -f wav -o rel_render.wav
$ python3 -I db.py rel_render.wav bundle/source.wav
  rel_render.wav:   -78.5 dB vs the source (best at 1 samples late, 44100 Hz, 2 ch, window 0.1-1.8 s)
```

`rel_residual.wav` sits next to the project and the render from the project's own directory comes back to the
source (-78.5 dB). The residual clip is stored project-relatively (`src="rel_residual.wav"`) - rendering such a
project from another directory is LMMS's own path handling, as the pitfalls say.

```
$ $B/lmms importstems run/bundle/stems.json run/projz.mmpz --bpm 98 --source run/bundle/source.wav
Imported 3 stems into run/projz.mmpz
$ ls -l run/projz.mmpz run/projz_residual.wav
-rw-rw-r-- 1 ... 687 projz.mmpz
-rw-rw-r-- 1 ... 705688 projz_residual.wav
project run/projz.mmpz: version=31 bpm=98   ... five tracks, only 'original mix' muted,
                                              residual clip src="run/projz_residual.wav"
```

Without `--source` nothing changed: `run/proj_nosrc.mmp` has the three stem tracks, and `ls run/proj_nosrc*`
shows only the project - no residual file.

### [x] `lmms --help`

```
$ $B/lmms --help | grep -n -A1 importstems
12:  importstems <json> <out> [--bpm N] [--source WAV]  Make project <out> from stem bundle <json>
13-  resave <in> <out>                     Load project <in> and save it as <out>
```

Directly above `resave`, two leading spaces and two spaces before `Make` (checked with `cat -A`:
`... [--source WAV]  Make project ...$`).

### Findings while implementing (no scope change, no PROPOSE needed)

- `sf_write_float` counts interleaved *samples*, not frames, in the libsndfile here (measured: 1000 items -> 500
  stereo frames). My first cut used it with a frame count and wrote a half-length residual; `sf_writef_float`,
  which counts frames, is what `AudioFileWave` uses and is what the code uses now, with a short-write guard that
  removes the partial file and reports `cannot write residual file <path>`.
- `libsndfile` does not clip float WAV data: the +1.8 fixture round-trips through the WAV untouched.
- The first cut of the `main.cpp` block let a rejected source mix fall through to `Imported <n> stems ...` and
  exit 0; the committed version returns EXIT_FAILURE after its own error line, verified by all eight CLI error
  cases above (every one `exit=1`, no project, no residual file).
- A stem WAV that is not audio is rejected because both decoders fail: `SampleDecoder` falls back to DrumSynth,
  and DrumSynth only accepts files carrying its own `[General] Version=DrumSynth1.x` header, so arbitrary text
  decodes to no samples and gives `cannot read stem file`.

### Commit

```
$ git checkout -b wp-1007-importstems-source-residual      # from HEAD 7a7f645a1, not main
$ git add include/StemImport.h src/core/StemImport.cpp src/core/main.cpp \
          tests/src/core/StemResidualTest.cpp tests/CMakeLists.txt \
          TASKS/WP-1007-importstems-source-residual-original.md
$ git diff --cached --stat        # the five source files of the spec
 include/StemImport.h                |  40 ++
 src/core/StemImport.cpp             | 199 +++++-
 src/core/main.cpp                   |  99 ++-
 tests/CMakeLists.txt                |   1 +
 tests/src/core/StemResidualTest.cpp | 699 +++++++++++++++++++++
$ git commit   # message: WP-1007: importstems --source - residual and muted
               # original-mix tracks, ending with the line "Agent: qwen-goldfish"
```

`tests/CMakeLists.txt` is the single added line `src/core/StemResidualTest.cpp` after
`src/core/StemImportTest.cpp`; the task file is new in the repo (committed exactly as installed, with this report
appended to its Handoff section and nothing else touched). Nothing was staged outside these six paths; the scratch
fixtures, the python/bash check
helpers and the build directory stay out of the repo (`build/` is gitignored). Not pushed, not merged; `git status`
is clean.
