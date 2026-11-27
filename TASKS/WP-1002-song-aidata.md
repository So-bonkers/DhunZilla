---
id: WP-1002
title: Song keeps the project's <aidata> element verbatim through load and save
phase: A
status: ready
depends_on: [WP-1001]
estimate_agent_hours: 0.75
human_review: none
touches: [include/Song.h, src/core/Song.cpp, tests/src/core/AiDataTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
DhunZilla stores its AI data (stem-split provenance, copilot history, ...) in the LMMS project file, as one
`<aidata>` element directly under `<song>` (adoption plan section 2, "v1"). Today `Song::loadProject` ignores elements
it does not know, so any `<aidata>` is silently dropped on the next save. This package makes `Song` keep that element
exactly as it was and gives the later AI code an accessor for it. It does NOT interpret the content.
Existing code this package reuses (read it first): `Song::loadProject` (the `while (!node.isNull() ...)` loop over the
children of `<song>`, next to `scales`/`keymaps`), `Song::saveProjectFile` (after `saveKeymapStates`),
`Song::clearProject` (called by `loadProject`, `createNewProject` and the templates), Qt's `QDomDocument::importNode`
/ `QDomNode::cloneNode`. Test style: `tests/src/tracks/AutomationTrackTest.cpp` (`Engine::init(true)` in
`initTestCase`, `Engine::destroy()` in `cleanupTestCase`). `lmms resave <in> <out>` (already on `main`) runs a project
through exactly this load + save path from the command line.

## Spec - normative (this task file is the contract)

### Files (these 4 source files, plus the task file; stage no others)
- `include/Song.h` - the two public methods below (next to `getKeymap`/`setKeymap`) and one private member.
- `src/core/Song.cpp` - load, save, clear and the two methods.
- `tests/src/core/AiDataTest.cpp` (new) - QtTest class `AiDataTest`, `QTEST_GUILESS_MAIN(AiDataTest)`; project files
  written into a `QTemporaryDir` (never fixed paths). A minimal project such as
  `<lmms-project version="31" type="song"><head bpm="120"/><song><trackcontainer type="song"/>...</song></lmms-project>`
  loads fine.
- `tests/CMakeLists.txt` - ONE added line `	src/core/AiDataTest.cpp` directly BEFORE the line `	src/core/ArrayVectorTest.cpp`.
(+ `TASKS/WP-1002-song-aidata.md` with the Handoff report filled.)

### Interface (exact, public in `class Song`)
```cpp
QDomElement aiData() const;                     // null element when the project has none; a detached deep copy
bool setAiData(const QDomElement& element);     // deep copy; null element clears; see below
```
Ownership: `Song` owns a private `QDomDocument` member that holds the data as its document element. `aiData()`
returns an unattached CLONE created in that member document (`cloneNode(true)`), so the returned element and its
`ownerDocument()` stay valid at least until the next `setAiData`, load or `clearProject`. Never return a node owned
by a local `QDomDocument` (QtXml nodes do not keep their document alive). Read-modify-write must work:
`auto e = song->aiData(); e.setAttribute("x", "1"); song->setAiData(e);`
Behaviour:
1. Load: when `loadProject` meets an element named `aidata` that is a DIRECT child of `<song>`, it keeps a deep copy.
   Only the FIRST such element is kept (later ones are ignored). An `aidata` anywhere else (deeper, or outside
   `<song>`) is ignored.
2. Save: `saveProjectFile` writes the kept element back as a direct child of `<song>`, as its LAST child (after
   `<keymaps>`), exactly once, verbatim: same tag, attributes (order may differ), child elements, text, CDATA
   sections (still CDATA) and comments. Nothing is written when there is none. Saving does not change the song's
   data (write a COPY into the save document, e.g. `importNode(..., true)`; `appendChild` of the stored node would
   move it): `aiData()` is the same afterwards, and every later save writes it again. Whitespace-only text and
   indentation need not be preserved: use the existing parser and writer unchanged.
3. Clear: `clearProject()` forgets it. So loading a project without `<aidata>` after one with it leaves none, and the
   next save writes none.
4. `aiData()` returns a deep copy: changing the returned element never changes the song's data.
5. `setAiData` does not touch the project's modified flag (`isModified()` is unchanged).
6. `setAiData(e)`: `e` null -> clear, return true. `e.tagName() == "aidata"` -> replace with a deep copy (later changes
   to `e` do not affect the song), return true. Any other tag -> return false and change NOTHING (the previous data
   stays).
No GUI change, no new file format version, no upgrade routine, no change to other elements of the project.

## Acceptance criteria
- [ ] A project with `<aidata>` (nested elements, attributes, an `&amp;` entity, a CDATA section) loaded and saved
      through the song model has an equal `<aidata>` (up to attribute order) as the last child of `<song>`.
- [ ] `lmms resave` of such a project keeps it; `lmms resave` of `data/projects/demos/Ashore.mmpz` adds none.
- [ ] Loading a project without `<aidata>` after one with it: `aiData()` is null and the save has none.
- [ ] `setAiData` rejects another tag (returns false, data unchanged); a null element clears; `aiData()` is a copy.
- [ ] Saving twice writes the same `<aidata>` twice and leaves `aiData()` unchanged; read-modify-write via
      `aiData()` + `setAiData()` keeps the old children and adds the change, and the next save has it.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `AiDataTest`.

## Out of scope - do NOT touch
- Everything except the 4 files above: no `main.cpp`, no `DataFile`, no GUI, no other `Song` behaviour.
- No interpretation or validation of what is inside `<aidata>`.

## Git
- Branch `wp-1002-song-aidata` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1002: Song keeps <aidata> through load and save`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1002-song-aidata.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### Files changed (exactly the 4 + task file)
`include/Song.h`, `src/core/Song.cpp`, `tests/src/core/AiDataTest.cpp` (new), `tests/CMakeLists.txt`,
`TASKS/WP-1002-song-aidata.md`. Branch `wp-1002-song-aidata` from HEAD (4ce59b9d9), one commit
`WP-1002: Song keeps <aidata> through load and save`. Not pushed, not merged.

Implementation notes:
- `Song` owns a private `QDomDocument m_aiData` holding the `<aidata>` as its document element;
  `aiData()` returns `m_aiData.documentElement().cloneNode(true)` (detached copy in that document,
  null element when none), `setAiData` imports into a fresh document.
- Load: new `else if` branch in the existing children-of-`<song>` loop of `loadProject` keeps the first
  direct-child `aidata` via `importNode(..., true)`; later/nested/external ones are never matched.
- Save: `saveProjectFile` appends `dataFile.importNode(m_aiData.documentElement(), true)` to
  `dataFile.content()` right after `saveKeymapStates` -> last child of `<song>`, exactly once, the song's
  own copy untouched.
- `clearProject()` resets `m_aiData`.

### Build (warning-free)
```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)   # then rebuilds with --out "$B"
$ grep -c -i warning $B/lz_build.log
0
```
($B = /tmp/lz_build.r1Hbp4; whole build log, zero warnings, exit 0)

### Unit tests (all 12, incl. new AiDataTest)
```
$ export QT_QPA_PLATFORM=offscreen
$ $B/tests/AiDataTest
********* Start testing of AiDataTest *********
PASS   : AiDataTest::initTestCase()
PASS   : AiDataTest::testLoadSaveKeepsAiData()
PASS   : AiDataTest::testOnlyFirstDirectAiDataKept()
PASS   : AiDataTest::testLoadWithoutAiDataClears()
PASS   : AiDataTest::testSetAiData()
PASS   : AiDataTest::testAiDataIsCopy()
PASS   : AiDataTest::testSaveTwiceAndReadModifyWrite()
PASS   : AiDataTest::cleanupTestCase()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 463ms
$ ctest --test-dir $B/tests
...
100% tests passed, 0 tests failed out of 12
```
Test coverage vs. criteria: [1] `testLoadSaveKeepsAiData` (attributes incl. `&amp;`, nested elements,
CDATA still CDATA, deep-compared order-insensitively, last child of `<song>`, exactly once);
[3] `testLoadWithoutAiDataClears`; [4] `testSetAiData` (wrong tag -> false + unchanged, null clears,
`isModified()` unchanged) + `testAiDataIsCopy`; [5] `testSaveTwiceAndReadModifyWrite`; plus
`testOnlyFirstDirectAiDataKept` (later direct siblings, one nested in `<trackcontainer>`, one sibling
of `<song>` - only the first direct child survives).

### resave acceptance (criterion 2)
Project carrying `<aidata version="1" note="drums &amp; bass">` with a nested `<stem>`, a CDATA section
and a comment, inserted before `</song>` of a resaved Ashore.mmp:
```
$ $B/lmms resave with_aidata.mmp resaved.mmp
Saved resaved.mmp
attrs in : {'version': '1', 'note': 'drums & bass'}
attrs out: {'note': 'drums & bass', 'version': '1'}   # equal up to attribute order
children in : ['stem']; children out: ['stem']
cdata in resaved file: CDATA                            # "<![CDATA[raw <markup> & "q"]]> kept as CDATA
text just before </song>: '...<!-- prov -->\n    </aidata>\n  '   # last child of <song>
aidata count in whole file: 1
```
`<!-- prov -->` comment kept as well. And:
```
$ $B/lmms resave data/projects/demos/Ashore.mmpz /tmp/wp1002-accept/Ashore.mmp
Saved /tmp/wp1002-accept/Ashore.mmp
$ grep -c "aidata" /tmp/wp1002-accept/Ashore.mmp
0
```

### PROPOSE (not done, out of scope)
None.

### Notes
- The saved file's `version` attribute is `31` (this tree's `UPGRADE_METHODS.size()`), matching the task
  file's minimal-project example; tests build their input by saving the Empty.mpt template and inserting
  the `<aidata>` text, so they stay version-agnostic (same technique as `SongLoadTest`).
- No `BLOCKED:`. One test-helper bug was found and fixed during development (self-closing
  `<trackcontainer/>` in the empty template made a decoy land as a direct child of `<song>`); the engine
  code behaved to spec from the first build.
