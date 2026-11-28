---
id: WP-1006
title: lmms importstems - headless import of an AI stem bundle as a new LMMS project
phase: A
status: ready
depends_on: [WP-1001, WP-1004]
estimate_agent_hours: 0.75
human_review: none
touches: [src/core/main.cpp]
---

## Context - why this exists
The DhunZilla AI sidecar splits a song into stems and writes `stems.json` + one WAV per stem. Two functions on
`main` already do the work: `loadStemBundle()` (`include/StemBundle.h`) reads and validates the bundle, and
`addStemTracks()` (`include/StemImport.h`) adds one sample track per stem, each on its own mixer channel. This package
adds the command-line action that ties them together, so a bundle becomes an LMMS project without the GUI (and so the
loop's checks and later the GUI action share one tested path).
Existing code this package reuses (read it first, do not reimplement it): the `resave` action in `src/core/main.cpp`
(first argument pass sets `coreOnly`; second pass parses its arguments with `noInputFileError()` / `usageError()`;
a block before the render block runs `Engine::init(true)`, does the work, tears the engine down and returns without
the event loop) - follow it closely. `loadStemBundle`, `addStemTracks`, `Song::tempoModel()`, `MinTempo`/`MaxTempo`
(`include/Song.h`), `Song::saveProjectFile`.

## Spec - normative (this task file is the contract)

### Command line
```
lmms importstems <json> <out> [--bpm N]
```
- Runs WITHOUT the GUI, like `resave`: the first argument pass sets `coreOnly = true` when it sees `importstems`. It
  must work with no display at all (`DISPLAY` unset, no `QT_QPA_PLATFORM`).
- Argument checks, in THIS order, all in the second argument pass and all before the bundle is read (exit 1, nothing
  written). Pass the strings below to `usageError` exactly as given, WITHOUT a final period: `usageError` itself prints
  `<message>.`:
  1. `<json>` missing: `noInputFileError()` (prints `No input file specified.`).
  2. `<out>` missing: `usageError("No output file specified")`.
  3. `<out>` not ending in `.mmp` or `.mmpz`: `usageError("Output file must end in .mmp or .mmpz")`.
  4. `--bpm` given directly after `<out>` but its value is missing, not an integer, or outside `MinTempo..MaxTempo`
     (10..999; 10 and 999 are valid; `98.5` and `98x` are not integers): `usageError("Invalid BPM (10-999)")`.
  Anything after that is unspecified.
- Then, before `Engine::init`: `loadStemBundle(<json>, &error)`. On failure print exactly
  `Could not import <json>: <error>` on stderr (`<json>` as given, `<error>` the function's message), exit 1, nothing
  written.
- Then `Engine::init(true)`; when `--bpm N` was given set the song tempo to N (`tempoModel().setValue(N)`; sample
  clips follow tempo changes, so their length in ticks matches N); then `addStemTracks(bundle, song)`; then
  `saveProjectFile(<out>)`; then tear down like `resave` and return without the event loop.
- Without `--bpm` the tempo stays LMMS's default (140).
- `<json>` and `<out>` may be relative paths (to the current directory). Messages repeat them as given,
  e.g. `Imported 3 stems into rel.mmp`, `Could not import bundle/nope.json: cannot read ...`.
- Success: print exactly one line `Imported <n> stems into <out>` on stdout (`<n>` the number of tracks added,
  `<out>` as given), exit 0.
- `saveProjectFile` returns false: print `Could not save <out>` on stderr (exactly that line), no `Imported` line, exit 1.
- `lmms --help` lists the action directly ABOVE the `resave` line, exactly:
  `  importstems <json> <out> [--bpm N]    Make project <out> from stem bundle <json>`
  (the description starts in the same column as the other actions' descriptions).

### Behaviour the check relies on
- The saved project has exactly one sample track per stem (named after the stems, sorted by name, as `addStemTracks`
  makes them), each on its own mixer channel named after the stem, each clip at position 0.
- Rendering the saved project (`lmms render <out> -f wav -o x.wav`) plays all stems at unity gain: it sounds like the
  stems summed.

## Acceptance criteria
- [ ] A 3-stem bundle (write a tiny one yourself: `stems.json` + three short 16-bit stereo WAVs; the files must have
      exactly `frames` frames) imports with `--bpm 98`: prints `Imported 3 stems into <out>`, exit 0; the project has
      `bpm="98"` and 3 sample tracks named after the stems; paste the commands and output.
- [ ] `lmms render` of that project gives a WAV of the expected length (paste it).
- [ ] Every error case above, in order, exits 1 with its message and writes nothing (paste them).
- [ ] `lmms --help` shows the new line above `resave`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Everything except `src/core/main.cpp`: no change to `StemBundle`, `StemImport`, `Song`, the GUI, tests.
- No residual / original-mix track, no tempo detection, no options other than `--bpm`.

## Git
- Branch `wp-1006-importstems-cli` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1006: lmms importstems - stem bundle to project`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1006-importstems-cli.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

## What changed
`src/core/main.cpp` only (+100 lines, 5 hunks, no line removed):
1. includes `StemBundle.h`, `StemImport.h`.
2. help text: `importstems <json> <out> [--bpm N]` line directly ABOVE `resave`, description starting in column 41
   like every other action (verified against the printed `--help`, see criterion 4).
3. first argument pass: `importstems` sets `coreOnly = true` (own `else if`, like `resave`).
4. second argument pass: new `else if( arg == "importstems" )` branch, modelled on the `resave` branch - consumes
   `<json>` and `<out>`, rejects an `<out>` whose `section('.', -1)` is not `mmp`/`mmpz`, then an optional
   `--bpm` directly after `<out>` (value must parse with `QString::toInt(&ok)` and be within `MinTempo..MaxTempo`).
   Order is exactly as specified: `noInputFileError()`, `usageError("No output file specified")`,
   `usageError("Output file must end in .mmp or .mmpz")`, `usageError("Invalid BPM (10-999)")`, all before anything
   is read. Strings are passed to `usageError` without a final period.
5. a block after the `resave` block and before the render block: `loadStemBundle(<json>, &error)` BEFORE
   `Engine::init(true)`; then `Engine::init(true)`, `tempoModel().setValue(N)` when `--bpm` was given (before
   `addStemTracks`, so the clips' tick lengths match N), `addStemTracks(bundle, Engine::getSong())`,
   `saveProjectFile(<out>)`, then the same teardown as `resave` (`delete app; Engine::destroy();
   NotePlayHandleManager::free();`) and return without `app->exec()`. Success prints exactly
   `Imported <n> stems into <out>`; a rejected bundle prints `Could not import <json>: <error>` on stderr;
   a failed save prints `Could not save <out>` on stderr and no `Imported` line.

Deliberate difference from `resave`: `<json>` is NOT stored in `fileToLoad`. The existing `fileCheck( fileToLoad )`
in `main` prints `The file <in> does not have any content.` and would pre-empt the specified
`Could not import <json>: cannot read <json>` for a missing bundle file, so `importstems` keeps its own
`importStemsJson` and lets `loadStemBundle` report the error (spec example:
`Could not import bundle/nope.json: cannot read ...`, verified below).

## Test data (written by the agent, lives outside the repo, not committed)
`<workspace>/par/.test-WP-1006/` - `mkbundle.py` (writes the bundle), `checks.sh` (all checks below, rerunnable:
`bash checks.sh <build-dir>`), `wavgain.py` (render-vs-stem-sum comparison), `checks.log` (the transcript below).
The bundle is `bundle/stems.json` + three 16-bit stereo 44100 Hz WAVs of exactly 44100 frames each
(`bass.wav` 110 Hz, `drums.wav` 440 Hz, `vocal.wav` 880 Hz, each ~0.15 full scale, 1.000 s). `stems.json` lists the
stems in REVERSE name order, so the order in the project also shows `loadStemBundle`'s sorting:
```json
{"schema": 1, "sample_rate": 44100, "channels": 2, "frames": 44100,
 "stems": [{"name": "vocal", "file": "vocal.wav", "frames": 44100},
           {"name": "drums", "file": "drums.wav", "frames": 44100},
           {"name": "bass",  "file": "bass.wav",  "frames": 44100}]}
```

## Handoff report - verification (all commands run by the agent)
Build with unit tests (skill lz-build; a `--out` dir on persistent storage because this sandbox isolates `/tmp`
per bash call). Build dir `$B` = `<workspace>/par/.build-WP-1006`.
```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out <workspace>/par/.build-WP-1006
...
100% tests passed, 0 tests failed out of 12
```
```
$ grep -c "warning:" $B/lz_build.log
0
$ grep -cE "warning:" $B/lz_build.log          # case-insensitive, for completeness
2
```
The 2 case-insensitive hits are LMMS's pre-existing locale messages (`Warning: dropping duplicate messages in
.../bs.qm`, `.../sr.qm`) from lrelease, not compiler warnings; no `main.cpp` warning. ctest (12/12 Passed):
ArrayVectorTest, SongLoadTest, AudioBufferTest, MathTest, ProjectVersionTest, RelativePathsTest, StemBundleTest,
StemImportTest, TimelineTest, AiDataTest, AutomatableModelTest, AutomationTrackTest.

Below, `lmms` = `$B/lmms`; `stdout:`/`stderr:` are separated by the harness script, `| ` prefixes stderr lines.
Paths below are abbreviated: `<T>` = `<workspace>/par/.test-WP-1006`.

- [x] **criterion 1** - 3-stem bundle with `--bpm 98`, exit 0, `bpm="98"`, 3 sample tracks named after the stems,
      each clip at position 0, each on its own mixer channel:
```
$ lmms importstems <T>/bundle/stems.json <T>/work/stems.mmp --bpm 98
exit=0
stdout: Imported 3 stems into <T>/work/stems.mmp        (od -c shows exactly this one line, 1 line total)
stderr: | Lv2 plugin SUMMARY: 0 of 0  loaded in 0 msecs.     (LMMS's own plugin scan line, as for render/resave)

$ grep -o '<head[^>]*bpm="[0-9]*"[^>]*>' work/stems.mmp
<head timesig_numerator="4" masterpitch="0" timesig_denominator="4" mastervol="100" bpm="98"/>
$ grep -c '<track type="2"' work/stems.mmp        # type 2 = SampleTrack
3
<track type="2" muted="0" name="bass" ...   <track type="2" ... name="drums"   <track type="2" ... name="vocal"
$ grep -c '<sampleclip[^>]*pos="0"' work/stems.mmp
3
<sampleclip muted="0" autoresize="1" pos="0" src=...bass.wav sample_rate="44100" off="0" len="78"/>   (drums, vocal same)
$ grep -c '<mixerchannel ' work/stems.mmp         # Master + one per stem, all volume="1"
4
<mixerchannel muted="0" num="0" volume="1" ... name="Master"
<mixerchannel muted="0" num="1" volume="1" ... name="bass"
<mixerchannel muted="0" num="2" volume="1" ... name="drums"
<mixerchannel muted="0" num="3" volume="1" ... name="vocal"
```
      Tracks are named bass, drums, vocal although `stems.json` lists vocal, drums, bass - `loadStemBundle`'s sort.

- [x] **criterion 2** - `lmms render` of that project, expected length:
```
$ lmms render <T>/work/stems.mmp -f wav -o <T>/work/render        exit=0
$ python3 wavgain.py <T>/work/render.wav <T>/bundle/*.wav
  render 107776 frames = 2.444 s (stems 1.000 s); RMS ratio render/sum per 10 ms: min 0.7090 max 0.9999 mean 0.9958
  frames identical to the summed stems (+/-2 LSB, offset <= 6 frames): 43823/44100 = 99.4%
```
      107776 frames of audio at 44100 Hz; the stems occupy the first 44100 frames = 1.000 s and the rest is
      silence (`lmms render` never renders less than its minimum song length, so the file is padded to
      ~1 bar = 2.449 s at 98 BPM; at 140 BPM the same bundle gives 1.712 s, at 999 BPM 1.196 s).

- [x] **criterion 3** - every error case, in the spec's order, exit 1 with its message and nothing written:
```
$ lmms importstems
exit=1  stderr: | No input file specified.
$ lmms importstems <T>/bundle/stems.json
exit=1  stderr: | No output file specified.
$ lmms importstems <T>/bundle/stems.json <T>/work/out.xml
exit=1  stderr: | Output file must end in .mmp or .mmpz.
$ lmms importstems ... out.mmp --bpm              exit=1  stderr: | Invalid BPM (10-999).
$ lmms importstems ... out.mmp --bpm 98.5         exit=1  stderr: | Invalid BPM (10-999).
$ lmms importstems ... out.mmp --bpm 98x          exit=1  stderr: | Invalid BPM (10-999).
$ lmms importstems ... out.mmp --bpm 0            exit=1  stderr: | Invalid BPM (10-999).
$ lmms importstems ... out.mmp --bpm 1000         exit=1  stderr: | Invalid BPM (10-999).
files in work before: render.wav stems.mmp
files in work after:  render.wav stems.mmp        (nothing written by any of the eight cases)
```
      (`usageError` prints the message plus `.` and the `Try "lmms --help"` tail, exactly as for `resave`.)
      The usage checks really run before the bundle is read - a bad `<json>` plus a bad `<out>` reports the `<out>`
      error, not the bundle error:
```
$ lmms importstems <T>/bundle/nope.json <T>/work/order.xml   exit=1  stderr: | Output file must end in .mmp or .mmpz.
$ lmms importstems <T>/bundle/nope.json                      exit=1  stderr: | No output file specified.
```
      Bundle rejected (read before `Engine::init`, nothing written):
```
$ lmms importstems <T>/bundle/nope.json <T>/work/err1.mmp
exit=1  stderr: | Could not import <T>/bundle/nope.json: cannot read <T>/bundle/nope.json
$ lmms importstems <T>/work/bad/stems.json <T>/work/err2.mmp     # stems.json claims 44099 frames, WAV has 44100
exit=1  stderr: | Could not import <T>/work/bad/stems.json: stem 'vocal': frames 44099 != 44100
$ ls work | grep -c 'err[12]\.mmp'
0                                                  (no err1.mmp / err2.mmp)
```
      `saveProjectFile` fails (`<out>`'s directory component is a regular file), LMMS's own line first, no
      `Imported` line on stdout:
```
$ lmms importstems <T>/bundle/stems.json <T>/work/blocker/x.mmp
exit=1  stdout: (empty)
        stderr: | "Could not open <T>/work/blocker/x.mmp for writing. You probably are not permitted ..."
                | Could not save <T>/work/blocker/x.mmp
```
      `--bpm` bounds (10 and 999 are integers in range and accepted):
```
$ lmms importstems <T>/bundle/stems.json <T>/work/bpm10.mmp --bpm 10    exit=0  stdout: Imported 3 stems into ...
$ grep -o 'bpm="[0-9]*"' work/bpm10.mmp | head -1   ->  bpm="10"
$ lmms importstems <T>/bundle/stems.json <T>/work/bpm999.mmp --bpm 999  exit=0  ->  bpm="999"
```
      Without `--bpm` the tempo stays at LMMS's default:
```
$ lmms importstems <T>/bundle/stems.json <T>/work/nobpm.mmp   exit=0   ->  bpm="140"
```
      Relative `<json>`/`<out>`, messages repeat them as given:
```
$ cd <T>/bundle && lmms importstems stems.json rel.mmp --bpm 98
exit=0  stdout: Imported 3 stems into rel.mmp
$ cd <T> && lmms importstems bundle/nope.json rel2.mmp
Could not import bundle/nope.json: cannot read bundle/nope.json     (rel2.mmp not written)
```
      `.mmpz` output (and `lmms dump` of it): `Imported 3 stems into <T>/work/pack.mmpz`, exit 0,
      `lmms dump work/pack.mmpz | grep -o 'bpm="..."'` -> `bpm="140"`.
      No display at all:
```
$ env -u DISPLAY -u QT_QPA_PLATFORM lmms importstems <T>/bundle/stems.json <T>/work/nodisp.mmpz --bpm 98
exit=0  stdout: Imported 3 stems into <T>/work/nodisp.mmpz
```

- [x] **criterion 4** - `lmms --help`, new line directly above `resave`, description in the same column (41) as all
      other actions (`$B/lmms --help`, Actions block):
```
Actions:
  <no action> [options...] [<project>]  Start LMMS in normal GUI mode
  dump <in>                             Dump XML of compressed file <in>
  compress <in>                         Compress file <in>
  render <project> [options...]         Render given project file
  rendertracks <project> [options...]   Render each track to a different file
  importstems <json> <out> [--bpm N]    Make project <out> from stem bundle <json>
  resave <in> <out>                     Load project <in> and save it as <out>
  upgrade <in> [out]                    Upgrade file <in> and save it as <out>
```

- [x] **criterion 5** - build warning-free (0 `warning:` lines in `$B/lz_build.log`) and `100% tests passed,
      0 tests failed out of 12` (transcript above).

## Behaviour the check relies on - render plays all stems summed at unity gain
`wavgain.py` compares the render against the sample-wise sum of the three stem WAVs:
```
stems.mmp  (--bpm 98):  frames identical to the summed stems (+/-2 LSB, offset <= 6 frames) 43823/44100 = 99.4%
nobpm.mmp  (140):       43823/44100 = 99.4%
bpm999.mmp (--bpm 999): 44047/44100 = 99.9%
bpm10.mmp  (--bpm 10):  39100/44100 = 88.7%
```
Frame-exact detail (frame-accurate, all four projects): in the steady part of the audio (0.25 s to the end of the
stems) the render equals the summed stems with a least-squares gain of 0.9998 and a residual of 1.0 LSB, max delta
1 LSB, at a constant 2-frame offset - unity gain, nothing mixed down or up. The non-identical frames are only
alignment/latency artefacts, never a gain change:
- the start of the clip is reproduced 1 frame late instead of 2 (so the frames are exact at a 1-frame offset;
  largest apparent delta there: 13386 at frame 516, i.e. the end of the first 512-frame render period);
- the 98 BPM project additionally loses the last ~225 frames (5 ms, from frame 43876) of the stems;
- only at `--bpm 10` is audio really missing: silence from ~23 ms to ~125 ms (see Observations).
Nothing in `main.cpp` touches gain or timing.

## Observations (no action taken, all outside this package's scope)
- Render length: `lmms render` writes its minimum song length, not the stems' length - at 98 BPM that is 107776
  frames (2.444 s, ~1 bar) with the audio in the first 1.000 s. A check on "expected length" has to account for
  that padding.
- The clip's tick length is HALF the sample's real length: with 1-second stems, saved `len` is 78 ticks at
  98 BPM, 112 at 140, 799 at 999, 8 at 10 - every one is exactly 0.500 s of music, i.e. half the 1.000 s of audio.
  Playback is not truncated at the clip end in the normal cases (99.4-99.9% of frames are reproduced), but at
  `--bpm 10` the ~0.5 s clip length does bite: the render is silent from ~23 ms to ~125 ms, so ~100 ms of the
  stems is dropped. Same at any tempo low enough that 0.5 s < the clip's tick length vs sample length.
  This comes from `SampleClip`/`addStemTracks` (WP-1004/LMMS), not from `main.cpp`.
- `importstems` has no short option/alias (spec: no options other than `--bpm`); a `--bpm` NOT directly after
  `<out>` is rejected by the pre-existing `Invalid option %1` branch, which the spec leaves unspecified.
- Extra positional arguments after `--bpm N` fall through to the pre-existing `fileToLoad` handling and are then
  checked by `fileCheck` (unspecified per spec); e.g. `importstems in.json out.mmp --bpm 98 junk` reports
  `The file junk does not have any content.`

## PROPOSE (outside this package's scope, for the human)
`SampleClip`'s auto-resize length for a stem clip is half the sample's duration (`len="78"` for a 1 s sample at
98 BPM), which drops audio for slow tempos (see Observations). Suggest a small WP measuring
`SampleClip::length()`/`changeLength()` against `Sample::length()` in `addStemTracks` (or an explicit
`clip->changeLength(...)` in `src/core/StemImport.cpp`) so a stem clip covers its whole file at any tempo;
WP-1006 cannot fix it because it may only touch `src/core/main.cpp`.

## Git
- Branch `wp-1006-importstems-cli` created from the integration base HEAD (`b31aa7a81`, WP-1002 included), not from
  main. Commit `WP-1006: lmms importstems - stem bundle to project`, staging exactly
  `src/core/main.cpp` and `TASKS/WP-1006-importstems-cli.md`. Not pushed, not merged. Working tree clean.
