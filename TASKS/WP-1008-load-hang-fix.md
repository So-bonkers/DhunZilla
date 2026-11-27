---
id: WP-1008
title: Song::loadProject no longer hangs on a non-track child of <trackcontainer>
phase: A
status: ready
depends_on: []
estimate_agent_hours: 0.5
human_review: none
touches: [src/core/Song.cpp, tests/src/core/SongLoadTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Verified bug (upstream LMMS too): `Song::loadProject` first counts the tracks of every `<trackcontainer>` (for the
loading progress). That `while (!nd.isNull())` loop moves to the next sibling ONLY inside
`if (nd.isElement() && nd.nodeName() == "track")`. Any other child of a `<trackcontainer>` - an XML comment, a run
of text, an unknown element - is never stepped past, so loading loops forever at 100% CPU. LMMS itself never writes
such children, but hand-edited or tool-generated projects (DhunZilla writes project XML) can contain them, and
`lmms render` / `lmms resave` then hang instead of failing or loading. This package fixes only that loop. It is an
upstream-candidate patch, so keep it minimal and in the file's style.
Existing code (read it first): `Song::loadProject` in `src/core/Song.cpp` (the block after
`QDomNodeList tclist=dataFile.content().elementsByTagName("trackcontainer");`), `TrackContainer::loadSettings`
(`src/core/TrackContainer.cpp`, which builds the tracks afterwards - do not change it), test style of
`tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` / `Engine::destroy()`).

## Spec - normative (this task file is the contract)

### Files (these 3 source files, plus the task file; stage no others)
- `src/core/Song.cpp` - the counting loop only: every child of a `<trackcontainer>` is stepped past exactly once,
  whatever its kind. Counting of `track` elements (including the pattern-track addition already there) is unchanged.
- `tests/src/core/SongLoadTest.cpp` (new) - QtTest class `SongLoadTest`, `QTEST_GUILESS_MAIN(SongLoadTest)`; project
  files written into a `QTemporaryDir`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/SongLoadTest.cpp` directly after `	src/core/RelativePathsTest.cpp`.
(+ `TASKS/WP-1008-load-hang-fix.md` with the Handoff report filled.)

### Behaviour
1. A project whose `<trackcontainer>` has comments and/or non-blank text before, between or after its `<track>`
   elements loads (no hang) with exactly its tracks, in order.
2. A project whose `<trackcontainer>` has an unknown element among its tracks loads (no hang); its real tracks are
   there in order. What `TrackContainer::loadSettings` makes of the unknown element is unchanged and out of scope.
3. Every existing project loads exactly as before (e.g. `data/projects/demos/Ashore.mmpz` through `lmms resave`
   keeps all its tracks).

## Acceptance criteria
- [ ] `SongLoadTest`: a minimal project with a comment and text between two sample tracks loads with exactly those two
      tracks, in order; one with an unknown element between them loads (no hang) with both tracks in order.
- [ ] `lmms resave` of such a hand-edited project exits 0 within seconds (paste the command and its output).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `SongLoadTest`.

## Out of scope - do NOT touch
- Everything except the 3 files above; no change to `TrackContainer`, `DataFile`, `main.cpp` or the rest of
  `loadProject`. No refactor of the loop beyond what the fix needs.

## Git
- Branch `wp-1008-load-hang-fix` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1008: loadProject - step past non-track children of trackcontainer`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1008-load-hang-fix.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### Change
`src/core/Song.cpp` — in the `<trackcontainer>` counting loop of `Song::loadProject`, `nd=nd.nextSibling();`
was inside `if (nd.isElement() && nd.nodeName() == "track")`, so any comment, text or unknown element was never
stepped past -> infinite loop at 100% CPU. The `nextSibling()` step now runs for every child; track counting is
unchanged. New test `tests/src/core/SongLoadTest.cpp` + one line in `tests/CMakeLists.txt`.

### Build + all unit tests (`lz_build.sh "$PWD" --test`, build dir /tmp/lz_build.EOrDuX)
```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out /tmp/lz_build.EOrDuX
/tmp/lz_build.EOrDuX                     # exit code 0
$ grep -c "warning:" /tmp/lz_build.EOrDuX/lz_build.log
0
$ tail lz_build.log
100% tests passed, 0 tests failed out of 11
```

### SongLoadTest (both cases: comment+text, unknown element)
```
$ QT_QPA_PLATFORM=offscreen /tmp/lz_build.EOrDuX/tests/SongLoadTest
PASS   : SongLoadTest::initTestCase()
PASS   : SongLoadTest::testLoadProjectWithCommentAndTextInTrackContainer()
PASS   : SongLoadTest::testLoadProjectWithUnknownElementInTrackContainer()
PASS   : SongLoadTest::cleanupTestCase()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 462ms
```
The test saves a two-sample-track project (from templates/Empty.mpt), hand-edits comments, non-blank text
(before/between/after the tracks) and optionally `<unknownwidget foo="bar"/>` into its `<trackcontainer>`, then
loads it: no hang, exactly the two sample tracks in order (in the unknown-element case the two sample tracks are
still there in order; TrackContainer additionally turns the unknown element into an instrument track — upstream
behaviour, unchanged, out of scope).

### `lmms resave` of a hand-edited project (criterion 2) — exits 0 in 0.28 s (previously hung forever)
Fixture: `Ashore.mmpz` resaved to `ashore.mmp`, then hand-edited with a comment + text after the song
`<trackcontainer>` opening tag, comment + text between the first two top-level tracks, an `<unknownwidget/>`
inside the nested patternstore container, and a comment + text before the closing tag.
```
$ QT_QPA_PLATFORM=offscreen time timeout 30 /tmp/lz_build.EOrDuX/lmms resave /tmp/wp1008-resave/ashore_edited.mmp /tmp/wp1008-resave/ashore_out.mmp
Saved /tmp/wp1008-resave/ashore_out.mmp
real    0m0.277s
exit=0
```
Track names in order, edited input vs output (`grep -o '<track [^>]*name="[^"]*"' | diff`): the only difference
is one extra instrument track generated from the `<unknownwidget/>` (out-of-scope TrackContainer behaviour);
all 42 original tracks are preserved, in order.

### Existing projects unchanged (criterion 3)
```
$ QT_QPA_PLATFORM=offscreen time /tmp/lz_build.EOrDuX/lmms resave data/projects/demos/Ashore.mmpz /tmp/wp1008-resave/ashore.mmp
Saved /tmp/wp1008-resave/ashore.mmp
real    0m0.312s
exit=0
$ grep -c "<track " /tmp/wp1008-resave/ashore.mmp
42
```

### Notes
- `PROPOSE:` `TrackContainer::loadSettings` turns any non-`track` child element of a `<trackcontainer>` without
  `metadata="1"` into a track (`Track::create` with `type` defaulting to 0 = Instrument) — silently adding tracks
  from stray elements like the unknown element above. Out of scope here; worth an upstream discussion.
- No other files touched; nothing pushed or merged. Branch `wp-1008-load-hang-fix`.

### Acceptance criteria
- [x] `SongLoadTest`: comment+text between two sample tracks -> exactly those two, in order; unknown element -> loads, both tracks in order.
- [x] `lmms resave` of a hand-edited project exits 0 within seconds (0.28 s, output above).
- [x] Build warning-free (0 warnings), all 11 unit tests pass, incl. `SongLoadTest`.
