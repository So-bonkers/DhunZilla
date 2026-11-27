# AGENTS.md — DhunZilla on LMMS (read this before writing anything in this repo)

This repo is a fork of LMMS (https://github.com/LMMS/lmms, GPLv2+). DhunZilla adds AI-native features on top of
LMMS's own engine and Qt GUI (plan: `dz/docs/PLAN.md`). The human is the product owner; all code is agent-written.

## Role & workflow
1. Work ONLY on the assigned work package (`TASKS/WP-XXXX-*.md`). Do not refactor, rename, reformat or "improve"
   anything outside its scope. Something outside scope must change? Write a `PROPOSE:` note in your handoff report.
2. Done = every acceptance criterion checked with evidence (the real commands and their output) in the task file's
   Handoff report, the build warning-free, and all unit tests passing.
3. Blocked > 30 minutes on the same error? Stop. Write a `BLOCKED:` section with a minimal reproduction, commit, stop.
   Never disable or weaken tests.

## Build and test (never run cmake, make or ctest by hand)
- Build: `B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)` (skill `lz-build`).
  It holds the shared build lock, fills the submodules, and prints the build dir: `$B/lmms` is the app,
  `$B/tests/<Name>Test` are the unit tests. Reuse a dir for rebuilds of the same tree with `--out "$B"`.
- Headless: always `export QT_QPA_PLATFORM=offscreen`. Render: `$B/lmms render <project> -f wav -o out.wav`.
  Load + re-save a project: `$B/lmms upgrade <in> <out.mmp>`. Uncompress: `$B/lmms dump <in.mmpz>`.
- Renders vary run-to-run by at most 1 LSB and are 2 samples late: compare audio with a tolerance, never bytes.
- Unit tests are QtTest (`tests/src/core/*Test.cpp`, `tests/src/tracks/*Test.cpp`), registered in the `LMMS_TESTS`
  list in `tests/CMakeLists.txt` (add one line there for a new test file; keep the list order).

## Repo layout rules
- Upstream LMMS code: `src/`, `include/`, `plugins/`, `data/`, `tests/`. Change it only where the task file says,
  in LMMS's own style (tabs, braces as in the surrounding file, `namespace lmms`). Keep changes small and
  upstreamable.
- DhunZilla-only code and docs: `dz/` (tools, docs). Task files: `TASKS/`.
- Submodule directories (see `.gitmodules`) are filled by the build tool and are NOT yours: never edit, add or
  commit anything inside them.
- No absolute `/home/...` paths in code, tests or docs (write `<workspace>` in docs).

## Hard rules
- AI output is always a NEW clip / track / file; never overwrite or destroy the user's audio or project data.
- No network access from LMMS code except to the local AI sidecar on 127.0.0.1.
- No new third-party dependency without an explicit line in the task file.
- Model weights are never committed. No secrets, tokens or credentials, ever.
- Commit style: `WP-XXXX: imperative summary`, one package per branch, stage explicit paths (never `git add -A`).
  Do not push, do not merge.
