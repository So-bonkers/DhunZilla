---
id: WP-1001
title: lmms resave <in> <out> - headless load of a project into the song model and save it again
phase: A
status: ready
depends_on: []
estimate_agent_hours: 0.75
human_review: none
touches: [src/core/main.cpp]
---

## Context - why this exists
DhunZilla work packages that change what a project stores (AI data, new song fields) need a headless way to prove
that LMMS keeps data through a real load and save. `lmms upgrade` does not do that: it only rewrites the XML through
`DataFile` and never loads the song model. This package adds a `resave` action that loads a project exactly like
`lmms render` does (core only, no GUI) and writes it back with `Song::saveProjectFile`.
Existing code this package reuses (read it first, do not reimplement it): `src/core/main.cpp` (the `render` path:
`coreOnly`, `Engine::init(true)`, `Engine::getSong()->loadProject(...)`; the helpers `fileCheck`, `usageError`,
`noInputFileError`), `Song::saveProjectFile` in `src/core/Song.cpp`.

## Spec - normative (this task file is the contract)

### Files (exactly these 2; stage no others)
- `src/core/main.cpp` - the new action (help text, argument parsing, the action itself).
- `TASKS/WP-1001-resave-cli.md` - this task file with the Handoff report filled.

### Interface
Command line (`<in>` is any project LMMS can load: `.mmp`, `.mmpz`, older formats are upgraded on load):
```
lmms resave <in> <out>
```
- Runs WITHOUT the GUI, like `render`: the first argument pass sets `coreOnly = true` when it sees `resave`. It must work with no display at all (`DISPLAY` unset, no `QT_QPA_PLATFORM`).
- Loads `<in>` with `Engine::init(true)` + `Engine::getSong()->loadProject(<in>)`, then saves with
  `Engine::getSong()->saveProjectFile(<out>)`. `<out>` must end in `.mmp` (written as XML) or `.mmpz` (written
  compressed); that is `saveProjectFile`'s existing behaviour, do not add your own compression logic. Any other
  `<out>` name (e.g. `out.xml`; `saveProjectFile` would silently append `.mmpz`) is rejected before loading:
  `usageError("Output file must end in .mmp or .mmpz")` (prints `Output file must end in .mmp or .mmpz.` on stderr),
  exit 1, nothing written.
- Then destroys the engine and exits WITHOUT starting the event loop.
- On success prints exactly one line `Saved <out>` (the `<out>` argument as given) on stdout and exits 0.
- `<out>` missing (`lmms resave <in>`): `usageError("No output file specified")` (prints `No output file specified.`
  on stderr), exit 1. `<in>` missing (`lmms resave`): `noInputFileError()` (prints `No input file specified.` on stderr), exit 1.
- `<in>` that does not exist or is empty: the existing `fileCheck(fileToLoad)` call in `main` handles it (prints
  `The file <in> does not have any content.` on stdout, exit 1, nothing written); do not change it.
- Argument checks happen in this order: `<in>` missing, then `<out>` missing, then `<out>` extension (all three in
  the second argument pass), then `fileCheck(<in>)`. So `lmms resave nonexistent.mmp` reports `No output file specified.`
- Extra arguments after `<out>`, and a non-empty `<in>` that is not a loadable project, are unspecified.
- `saveProjectFile` returns false (e.g. `<out>`'s directory does not exist or is a file): print `Could not save <out>`
  on stderr, exit 1, and do NOT print the `Saved` line. (LMMS may print its own error line first; leave it.)
- `lmms --help` lists the action in the Actions block, directly ABOVE the `upgrade` line, exactly:
  `  resave <in> <out>                     Load project <in> and save it as <out>` (the description starts in the
  same column as the other actions' descriptions).
- Do NOT implement it with `DataFile` alone (that is `upgrade`); the song model must load the project.

### Behaviour the check relies on
- Resaving `data/projects/demos/Ashore.mmpz` gives an XML file whose root is `lmms-project` with a `song` element,
  the same number of `track` elements as the input, and `scales` + `keymaps` elements under `song` (the song model
  always saves them; the old input file has neither).
- Rendering the resaved file sounds the same as rendering the input (residual below -50 dB).
- Resaving the resaved file again gives the same XML up to attribute order (Qt does not keep attribute order stable
  across a reload; compare with attributes sorted, never byte-for-byte).

## Acceptance criteria
- [ ] `mkdir -p /tmp/x && lmms resave data/projects/demos/Ashore.mmpz /tmp/x/a.mmp` prints `Saved /tmp/x/a.mmp`, exits 0, and the file
      has `scales` and `keymaps` under `song`.
- [ ] `lmms render` of `a.mmp` and of the original match within -50 dB (paste both render commands and a comparison).
- [ ] `lmms resave a.mmp b.mmp`: `a.mmp` and `b.mmp` are equal XML up to attribute order.
- [ ] `lmms resave Ashore.mmpz` exits 1 with `No output file specified.` on stderr; `lmms resave` exits 1 with `No input file specified.` on stderr.
- [ ] Run from `/tmp/x`, `lmms resave <abs>/Ashore.mmpz rel.mmp` prints exactly `Saved rel.mmp`.
- [ ] `lmms resave Ashore.mmpz out.xml` exits 1 with `Output file must end in .mmp or .mmpz.`, nothing written.
- [ ] Saving into a path whose directory is a regular file exits 1 with `Could not save <out>` on stderr and no `Saved` line.
- [ ] An empty or missing `<in>` exits 1 with `The file <in> does not have any content.` and writes nothing.
- [ ] `lmms --help` shows the new line above `upgrade`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Every file except `src/core/main.cpp` (and this task file): no changes to `Song`, `DataFile`, tests, CMake.
- No new options for `resave` (no `--format`, no writing the project to stdout).

## Git
- Branch `wp-1001-resave-cli` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1001: lmms resave - headless load and save of a project`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1001-resave-cli.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

## Previous attempt failed
| WP-1001-resave-cli | 0 | 15 | wp-1001-resave-cli@73f9e402f | FAIL (logs/WP-1001-resave-cli.check.log) | ? | triage |

The last hidden check reported these failing assertions (fix them this time):

- FAIL scope_only_allowed_files

Fix this attempt: the branch was recreated from the current integration base
(HEAD `7c8dff80d`, WP-1003 included) with `git checkout -B wp-1001-resave-cli`; the previous
branch had been cut from `f0e0d4c8c`, so its diff showed the WP-1003 files as deletions.
Only the two allowed paths are staged.

## What changed
`src/core/main.cpp` only (+59/-1, four hunks):
1. help text: `resave <in> <out>` action line directly above `upgrade`
2. first parsing pass: `resave` sets `coreOnly = true`
3. second parsing pass: consume `<in>` (-> `fileToLoad`, so the existing `fileCheck` validates it)
   and `<out>`; `<in>` missing -> `noInputFileError()`, `<out>` missing -> `usageError("No output file
   specified")`, `resaveOut.section('.', -1)` not `mmp`/`mmpz` -> `usageError("Output file must end in
   .mmp or .mmpz")` — `section('.', -1)` mirrors `DataFile::nameWithExtension`'s own extension test
4. before the render block: `Engine::init(true)` + `Engine::getSong()->loadProject(fileToLoad)` +
   `saveProjectFile(resaveOut)`, then `delete app; Engine::destroy(); NotePlayHandleManager::free();`
   and return without `app->exec()`; on save failure `Could not save <out>` on stderr, exit 1,
   else exactly `Saved <out>` on stdout, exit 0.

## Handoff report - verification (all commands run by the agent)

Build (skill lz-build; a `--out` dir on persistent storage was used because this agent sandbox
isolates `/tmp` per bash call):
```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test \
      --out <workspace>/par/.build-WP-1001
...
100% tests passed, 0 tests failed out of 9
$ grep -icE "warning:" <workspace>/par/.build-WP-1001/lz_build.log
0
```
(ctest: ArrayVectorTest, AudioBufferTest, AutomatableModelTest, AutomationTrackTest, MathTest,
ProjectVersionTest, RelativePathsTest, StemBundleTest, TimelineTest — all Passed.)
Below `lmms` = `<workspace>/par/.build-WP-1001/lmms`, run with `QT_QPA_PLATFORM=offscreen` unless noted.

- [x] resave Ashore -> /tmp/x/a.mmp; scales+keymaps under song:
```
$ lmms resave data/projects/demos/Ashore.mmpz /tmp/x/a.mmp ; echo exit=$?
Saved /tmp/x/a.mmp
exit=0
$ grep -c '<lmms-project' /tmp/x/a.mmp; grep -c '<song>' /tmp/x/a.mmp; grep -c '<scales>' /tmp/x/a.mmp; grep -c '<keymaps>' /tmp/x/a.mmp
1 1 1 1        (scales and keymaps appear once each inside <song>: sed -n '/<song>/,/<\/song>/p' | grep -cE '<(scales|keymaps)>' -> 2)
```
- [x] render equality:
```
$ lmms render data/projects/demos/Ashore.mmpz -f wav -o /tmp/x/orig.wav        # exit 0
$ lmms render /tmp/x/a.mmp -f wav -o /tmp/x/resaved.wav                        # exit 0
$ python3 wavdiff.py /tmp/x/orig.wav /tmp/x/resaved.wav        # sample-wise RMS residual
samples=5594368 residual_rms=0.0004 signal_rms=5498.3895 residual=-142.28 dB   # far below -50 dB
```
- [x] resave round-trip (attributes sorted, never byte-for-byte):
```
$ lmms resave /tmp/x/a.mmp /tmp/x/b.mmp ; Saved /tmp/x/b.mmp
$ python3 xmlcmp.py /tmp/x/a.mmp /tmp/x/b.mmp
XML EQUAL up to attribute order
```
- [x] usage errors:
```
$ lmms resave data/projects/demos/Ashore.mmpz            # stdout empty
No output file specified.                (stderr)         exit=1
$ lmms resave
No input file specified.                 (stderr)         exit=1
```
- [x] run from /tmp/x with absolute `<in>`, relative `<out>`: stdout is exactly the line (od dump):
```
$ cd /tmp/x && lmms resave <workspace>/par/WP-1001-resave-cli/data/projects/demos/Ashore.mmpz rel.mmp
Saved rel.mmp                                            exit=0
$ od -c o3 | head -1
0000000   S   a   v   e   d       r   e   l   .   m   m   p  \n
```
- [x] bad `<out>` extension, rejected before loading, nothing written:
```
$ lmms resave data/projects/demos/Ashore.mmpz /tmp/x/out.xml
Output file must end in .mmp or .mmpz.   (stderr)         exit=1
$ ls /tmp/x/ | grep -i out               -> nothing written
```
- [x] `<out>` whose directory component is a regular file (LMMS prints its own qWarning line first):
```
$ touch /tmp/x/blocker
$ lmms resave data/projects/demos/Ashore.mmpz /tmp/x/blocker/x.mmp
"Could not open /tmp/x/blocker/x.mmp for writing. ..."   (stderr, LMMS's own line)
Could not save /tmp/x/blocker/x.mmp                      (stderr) exit=1, stdout has no Saved line
```
- [x] missing and empty `<in>` (existing fileCheck, unchanged, prints on stdout):
```
$ lmms resave /tmp/x/nope.mmp /tmp/x/z.mmp
The file /tmp/x/nope.mmp does not have any content.       exit=1, z.mmp not written
$ : > /tmp/x/empty.mmp
$ lmms resave /tmp/x/empty.mmp /tmp/x/z2.mmp
The file /tmp/x/empty.mmp does not have any content.      exit=1, z2.mmp not written
```
- [x] argument-check order (`<out>` missing reported before fileCheck):
```
$ lmms resave nonexistent.mmp
No output file specified.                (stderr)         exit=1
```
- [x] `lmms --help` Actions block shows the new line directly above `upgrade`, description column aligned:
```
  rendertracks <project> [options...]   Render each track to a different file
  resave <in> <out>                     Load project <in> and save it as <out>
  upgrade <in> [out]                    Upgrade file <in> and save as <out>
```
- [x] works with no display at all:
```
$ env -u DISPLAY -u QT_QPA_PLATFORM lmms resave <abs>/Ashore.mmpz nodisp.mmpz
Saved nodisp.mmpz                                        exit=0, 17 KB compressed .mmpz
```

## Observations (no action taken, all in-scope)
- Track-count detail for "same number of track elements as the input": the raw dump of
  Ashore.mmpz has 43 `<track` elements, of which one is the hidden global "Automation track"
  (`song`-direct child, old type 6, one `<time>` node automating Tempo). LMMS's own
  `DataFile::upgrade_noHiddenAutomationTracks()` (src/core/DataFile.cpp) removes that hidden
  track during the version upgrade — before any song-model code runs — and the XML-only
  `lmms upgrade` path confirms it: `upgrade` output has 42 `<track `, resave output has 42 `<track `.
  All 42 visible tracks are preserved with identical names.
- `resave` deliberately has no `--resave`/`-R` alias (spec: no new options).
