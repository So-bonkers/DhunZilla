---
id: WP-1005
title: AiSidecarClient - Qt client for the AI sidecar's HTTP job API (submit, status, result) and its launcher
phase: B
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [CMakeLists.txt, include/AiSidecarClient.h, src/core/AiSidecarClient.cpp, src/core/CMakeLists.txt, tests/src/core/AiSidecarClientTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Phase B of the adoption plan (`dz/docs/PLAN.md`) puts the AI features in the GUI, and every one of them is a sidecar
job: LMMS submits a job, polls it, and reads its result. The sidecar is an existing Python process with an existing
HTTP/JSON job API that this package does NOT change; it adds the LMMS side of that conversation: a small client for
submit / status / result, and a launcher that starts the sidecar on a port the OS picks and finds out which port that
was. Later packages put a job panel and the context-menu actions on top of these three calls, and their tests reuse
the same fake-server set-up written here. No GUI and no CLI action in this package.

The sidecar API this package speaks (from the sidecar's own `docs/spec/sidecar-protocol.md`, unchanged):
```
POST /jobs    body {"backend": <id>, "task": <id>, "params": {...}}   -> HTTP 202 {"job_id": <id>}
GET  /jobs/<job_id>                                                   -> HTTP 200 job snapshot
GET  /jobs/<job_id> of a done job carries "result"; a failed job carries "error"
a rejected request answers HTTP 4xx/5xx with {"error": {"code": ..., "message": ..., "retryable": ...}}
```
A job snapshot is a JSON object with `job_id`, `backend`, `task`, `state` (one of `queued`, `running`, `cancelling`,
`done`, `failed`, `cancelled`), `progress` (a number 0..1 or null) and, when it has them, `result` and `error`. There
is no `/jobs/<job_id>/result` endpoint: the result is read out of the snapshot. The sidecar lifecycle is also fixed:
the app spawns it with `--port 0` and reads the port it was given from the line it prints on standard output,
`SIDECAR_PORT=<n>`. Do not invent endpoints or lifecycle lines beyond the ones above.

Existing code this package reuses / imitates (read it first, do not reimplement it): `loadStemBundle()` in
`include/StemBundle.h` + `src/core/StemBundle.cpp` - the house style for "return a value, set `*error` on failure,
`QString* error = nullptr` default, `*error` left unchanged on success"; the header style and GPL header of
`include/StemBundle.h`; `QProcess` use is like LMMS's own `QProcess` call sites (e.g. `src/core/Microtuner.cpp`).
Qt's own `QNetworkAccessManager` + `QProcess` do all the work - no new third-party library. The adoption plan's sketch
says "src/ai/"; like `StemBundle` and `StemImport` before it, this package keeps its code in `include/` +
`src/core/AiSidecarClient.cpp` (the fork has no `src/ai/` target yet, and `src/core/CMakeLists.txt` is where core
sources are listed) - a later package may move it, nothing in this one depends on the location.

New dependency (explicit line, per the repo rules): Qt's own **Network** module (`Qt5 Network`, the same Qt the rest
of LMMS already builds against). It is not in `CMakeLists.txt` yet; the two CMake edits below add it. The client talks
to the sidecar on `127.0.0.1` only - the repo rule allows no other network access from LMMS code.

## Spec - normative (this task file is the contract)

### Files (these 6 source files, plus the task file; stage no others)
- `include/AiSidecarClient.h` (new) - the four free functions below, in `namespace lmms` + `namespace ai`, include
  guard `LMMS_AI_SIDECAR_CLIENT_H`, GPL header like `include/StemBundle.h`. There is no client class and no object to
  construct: each call is one self-contained request. Forward-declare `class QProcess;` and include
  `"lmms_export.h"`, `<memory>`, `<QJsonObject>`, `<QString>`, `<QStringList>`.
- `src/core/AiSidecarClient.cpp` (new) - the implementation.
- `src/core/CMakeLists.txt` - ONE added line `	core/AiSidecarClient.cpp` at its sorted place (before `	core/AudioBuffer.cpp`).
- `tests/src/core/AiSidecarClientTest.cpp` (new) - QtTest class `AiSidecarClientTest`,
  `QTEST_GUILESS_MAIN(AiSidecarClientTest)`. Fake sidecars are written into a `QTemporaryDir` and made executable
  (never fixed paths); no engine (`Engine::init`) is needed. Pitfall (verified): raw string literals inside a QtTest
  class body can break moc 5.15 here - it stops emitting that class's meta-object and the test fails to link with
  `undefined reference to vtable for AiSidecarClientTest`; write the JSON fixtures as ordinary escaped C++ strings.
- `tests/CMakeLists.txt` - ONE added line `	src/core/AiSidecarClientTest.cpp` at its sorted place (after
  `	src/core/AiDataTest.cpp`).
- `CMakeLists.txt` (top level) - exactly these two edits, nothing else in the file:
  1. the line
     `find_package(Qt${QT_VERSION_MAJOR} ${LMMS_QT_MIN_VERSION} COMPONENTS Core Gui Widgets Xml Svg REQUIRED)`
     becomes
     `find_package(Qt${QT_VERSION_MAJOR} ${LMMS_QT_MIN_VERSION} COMPONENTS Core Gui Widgets Xml Svg Network REQUIRED)`
  2. in `set(QT_LIBRARIES ...)`, the line `	Qt${QT_VERSION_MAJOR}::Network` is added directly after the line
     `	Qt${QT_VERSION_MAJOR}::Svg`.

### Interface (exact)
```cpp
namespace lmms {
namespace ai {

LMMS_EXPORT bool submitJob( int port, const QString& backend, const QString& task,
	const QJsonObject& params, QString* jobId, QString* error = nullptr, int timeoutMs = 10000 );
LMMS_EXPORT bool jobStatus( int port, const QString& jobId, QJsonObject* status,
	QString* error = nullptr, int timeoutMs = 10000 );
LMMS_EXPORT bool jobResult( int port, const QString& jobId, QJsonObject* result,
	QString* error = nullptr, int timeoutMs = 10000 );
LMMS_EXPORT std::unique_ptr<QProcess> launchSidecar( const QString& program,
	const QStringList& arguments, int* port, QString* error = nullptr, int timeoutMs = 10000 );

} // namespace ai
} // namespace lmms
```
All four functions carry BOTH defaults exactly as written above: `QString* error = nullptr` on all four and
`int timeoutMs = 10000` on all four (the spelling `QString* error = nullptr` and `int timeoutMs = 10000` is checked
in the header, wrapped lines allowed, comments ignored). A caller may leave them out, and what they default to is part of the contract:
a request call that omits `timeoutMs` times out after 10000 ms and reports `sidecar request timed out after 10000 ms`.

Every request goes to `http://127.0.0.1:<port>` and nowhere else, and blocks - processing events while it waits -
until the sidecar answered or `timeoutMs` milliseconds passed, so none of the three request functions may be called
from an engine or realtime thread. `timeoutMs` is ONE DEADLINE for the whole call, measured from the moment the
request is sent; it is not an idle or per-read timeout and nothing the sidecar sends restarts it: an answer that
drips in one byte at a time is abandoned at `timeoutMs` with the timeout message. The call returns at about that time. No retries: one
call sends at most one request. On failure exactly one message goes to `*error` (when `error` is not null); on success
`*error` is left unchanged. Output parameters (`*jobId`, `*status`, `*result`, `*port`) are written on success only. `error` may be null in every call, also when it fails.

Redirects and proxies: a 3xx answer is NOT followed (the request sets `QNetworkRequest::RedirectPolicyAttribute` to
`QNetworkRequest::ManualRedirectPolicy`), so a 302 is simply an unexpected status and its message is
`HTTP 302 from /jobs/j7`. The sidecar call also never goes through somebody else's proxy: the code sets the proxy of
the `QNetworkAccessManager` it uses to `QNetworkProxy::NoProxy` (checked in the source; a request to 127.0.0.1 is not
proxied by Qt 5.15 in any case, so this cannot be seen through a fake sidecar).

A `port` outside `1..65535` - `0`, `-1`, `65536` and `70000` among them - makes each of `submitJob`, `jobStatus` and
`jobResult` return false with the error `invalid sidecar port <port>` without sending anything. `1` and `65535` are
ordinary ports and must be sent to: with nothing listening there `jobStatus( 1, "j7", &status, &error )` fails with
`cannot reach http://127.0.0.1:1/jobs/j7`, not with `invalid sidecar port 1`, and the same for `65535`.

1. `submitJob(port, backend, task, params, &jobId, &error)` - `POST /jobs`, header `Content-Type: application/json`,
   body exactly the JSON object with the three keys `backend`, `task` and `params`. `params` is always sent, as a JSON
   object (an empty one when the caller passes none). Success is HTTP **202** - not 200 - whose body has a non-empty
   string `job_id`: that goes to `*jobId`, return true.
2. `jobStatus(port, jobId, &status, &error)` - `GET /jobs/<jobId>` (the id is put in the path as given). Success is
   HTTP 200 with a JSON object body: that object goes to `*status` unchanged - all its keys, nested objects and
   arrays, and a `progress` of null stay null. Nothing is interpreted.
3. `jobResult(port, jobId, &result, &error)` - asks for the same snapshot as `jobStatus` (same path, same rules) and
   then:
   - the snapshot has a `result` key whose value is a JSON **object** -> that object goes to `*result`, return true.
     This is checked first, so a snapshot with both a `result` object and `"state": "failed"` still yields the result.
     A `result` that is not an object (`"result": "stems.json"`, `"result": null`, `"result": [1]`) is not a result;
   - otherwise, if `state` is `failed` AND `error` is an object whose `message` is a string -> return false with
     `job <jobId> failed: <that message>`. Both halves are needed: a snapshot whose `error.message` is a string but
     whose `state` is not `failed` (say `running`) is not a failed job, and a snapshot with `"state": "failed"` whose
     `error` is a plain string has no message to report;
   - otherwise -> return false with `no result for job <jobId>`.
4. On failure exactly ONE message goes to `*error`, chosen in THIS order (the first that applies):
   1. the request did not complete within `timeoutMs`: `sidecar request timed out after <timeoutMs> ms` - the number
      is the `timeoutMs` this call used, its argument or its default
   2. no HTTP response arrived at all (nothing listening on that port): `cannot reach <url>` - `<url>` is the full
      request URL, e.g. `cannot reach http://127.0.0.1:43210/jobs`
   3. the HTTP status is not the expected one (202 for `POST /jobs`, 200 for `GET /jobs/<jobId>`, so a 200 answer to
      `submitJob` is an error, and so is a 3xx): if the body is a JSON object holding an `error` object whose
      `message` is a non-empty string, the message is `<code>: <message>` when `error.code` is a non-empty string,
      and `<message>` when it is not; otherwise the message is `HTTP <status> from <path>` (`<path>` is `/jobs` or
      `/jobs/<jobId>`)
   4. the body is not valid JSON, or is valid JSON that is not an object: `invalid JSON from <path>`
   5. `POST /jobs` only: a 202 whose body has no `job_id`, or one that is not a string, or an empty string:
      `missing job_id in /jobs`

### Launcher `launchSidecar` (exact)
1. The process is started with `arguments` followed by exactly the two arguments `--port` and `0`, in that order and
   last: `launchSidecar( "/srv/sidecar", {"serve"}, &port )` runs `/srv/sidecar serve --port 0`. No other argument is
   added and the environment is not changed.
2. Its standard output is scanned for `SIDECAR_PORT=` followed by digits; other text on the line does not matter. A
   number counts only once something that is not a digit follows it - a newline, a space, any other character - or
   once the process's output has ENDED. While the process is still running its output has not ended, so digits that
   are still open at the end of what has been read are not a number yet, and if the next read continues them the
   digits join up: an output that arrives as `SIDECAR_PORT=41` and then, later, `234\n` announces **41234**, not 41;
   and `SIDECAR_PORT=41` alone, from a process that is still running, announces nothing at all. When the process has
   stopped, its output has ended, so a last line `SIDECAR_PORT=41234` without a newline announces 41234. Announcements
   are not tied to lines: `SIDECAR_PORT=41234 ` (a space) or `SIDECAR_PORT=41234x` from a process that keeps running,
   with no newline at all, announces 41234 at once, and so does `INFO ready SIDECAR_PORT=41234` followed by a newline.
   The FIRST announcement that counts and whose number is a port in `1..65535` wins. Announcements whose number is
   out of that range (0, 65536, 70000) or whose value is not digits (`SIDECAR_PORT=abc`) are ignored and scanning
   continues. `1` and `65535` are valid.
3. Only the standard output is scanned: standard error is never scanned, so a sidecar that announces
   `SIDECAR_PORT=41111` on standard error only has announced nothing.
4. Success: the port goes to `*port`, the running process is returned, and the caller owns it (it terminates it). If it
   announced and then stopped, the (finished) process is still returned and the call succeeds;
   `*error` is left unchanged.
5. Failure - the process stops, or the `timeoutMs` deadline passes, without an announcement that counts: return
   nullptr, set `*error` to exactly `sidecar did not announce a port`, leave `*port` unchanged, and leave no process
   behind: a process that was started is killed and waited for, so it is gone when the call returns.
6. The program cannot be started at all: return nullptr with `*error` exactly `cannot start <program>` (`<program>`
   exactly as given) and `*port` unchanged.
7. `timeoutMs` is ONE DEADLINE for the whole launch, counted from the moment the process is started - the same rule
   as for the three request functions. Output does NOT extend it: a sidecar that prints a line every 0.4 seconds and
   announces its port after about 1.6 seconds fails with `sidecar did not announce a port` when `timeoutMs` is 1000
   (and no process of it is left running), and succeeds with that port when `timeoutMs` is 6000. A process that stops
   ends the wait immediately - the call returns then, it does not wait out `timeoutMs`.

## Acceptance criteria
- [x] With a fake sidecar (a `QTcpServer` on 127.0.0.1 answering one canned response per request is enough - the
      client processes events while it waits, so the fake can run in the test thread):
      `ai::submitJob( port, "demucs", "separate", params, &jobId, &error )` sends exactly one `POST /jobs` with
      `Content-Type: application/json` and a body with `backend`, `task`, `params`; a 202 with `{"job_id":"j7"}`
      returns true and `j7`, and leaves `*error` untouched. Paste the test output.
- [x] `submitJob` against a 200 answer fails with `HTTP 200 from /jobs`; a 202 whose `job_id` is absent, not a string
      or empty fails with `missing job_id in /jobs`; an empty `params` is still sent as `{}`; a 422 with
      `{"error":{"code":"unknown_backend","message":"no backend mockgen","retryable":false}}` fails with
      `unknown_backend: no backend mockgen`; a 202 with the body `not json` (or `[1,2]`) fails with
      `invalid JSON from /jobs`.
- [x] `ai::jobStatus( port, "j7", &status )` does a `GET /jobs/j7` and passes the snapshot through unchanged (nested
      object, `progress` null); a 404 with
      `{"error":{"code":"unknown_job","message":"no job j7 (it may have expired)","retryable":false}}` fails with
      `unknown_job: no job j7 (it may have expired)`; a 422 whose error object has no `code` fails with just that
      message, `bad request`; a 404 with `{"error":{"code":"unknown_job","message":"gone","retryable":false}}` fails
      with `unknown_job: gone`; a 500 with a non-JSON body fails with `HTTP 500 from /jobs/j7`; a 404 whose error
      object has an empty
      `message` fails with `HTTP 404 from /jobs/j7`; a 200 with a non-JSON, JSON-array or empty body fails with
      `invalid JSON from /jobs/j7`; a 302 that points at another path on the same fake is not followed - it fails
      with `HTTP 302 from /jobs/j7` and the fake sees exactly one request.
- [x] `ai::jobResult( port, "j7", &result )` returns the `result` object of a done job (one request only),
      `no result for job j7` when the snapshot has none, and `job j7 failed: model not downloaded` for a failed job
      whose `error.message` is that; a snapshot with BOTH a `result` object and `"state": "failed"` yields the result;
      a snapshot with `"state": "failed"` whose `error` is a plain string (no `error.message`) fails with
      `no result for job j7`, not with a `job j7 failed: ...` message; a snapshot with `"result": "stems.json"` or
      `"result": null` fails with `no result for job j7`; a snapshot with `"state": "running"` and
      `"error":{"code":"c","message":"not yet"}` also fails with `no result for job j7`; `*result` stays untouched in
      every failing case.
- [x] Nothing listening on the port: the error is exactly `cannot reach http://127.0.0.1:<port>/jobs/j7` for
      `jobStatus` and `cannot reach http://127.0.0.1:<port>/jobs` for `submitJob`. A fake that accepts the connection
      and never answers, with `timeoutMs` 400: exactly `sidecar request timed out after 400 ms`, for `jobStatus`,
      `submitJob` and `jobResult` alike; a call that leaves `timeoutMs` at its default reports
      `sidecar request timed out after 10000 ms`. `submitJob( 0, ...)`, `jobStatus( -1, ...)` and `jobResult( 65536,
      ...)` - and every other out-of-range port on all three functions - fail with `invalid sidecar port <port>` and
      send nothing, while port `1` and port `65535` are sent to (their error there is `cannot reach ...`, never
      `invalid sidecar port 1` / `invalid sidecar port 65535`).
- [x] Launcher: a script fake sidecar records its arguments as `serve --port 0` (and that it still sees the environment
      it was started with); the port of `SIDECAR_PORT=41234` is
      returned among other output lines and `*error` is left untouched; `SIDECAR_PORT=abc`, `SIDECAR_PORT=0`,
      `SIDECAR_PORT=70000` and `SIDECAR_PORT=65536` are skipped in favour of a later valid one (`65535` and `1` are
      accepted); a number counts only once a non-digit follows it, so an output that arrives as `SIDECAR_PORT=41` and
      then as `234\n` gives 41234, while `SIDECAR_PORT=41` from a process that keeps running announces nothing (that
      fails with `sidecar did not announce a port` at the deadline); a last line `SIDECAR_PORT=41234` with NO newline,
      from a process that then stops, gives 41234; `timeoutMs` is one deadline for the whole launch - a script that
      prints a line every 0.4 s and announces after about 1.6 s fails with `sidecar did not announce a port` at
      `timeoutMs` 1000 (returning at about 1000 ms, not after the script ends, and leaving no process behind) and
      returns that port at `timeoutMs` 6000; a `SIDECAR_PORT=41111` printed only on standard error is not an
      announcement - that fails with `sidecar did not announce a port`, leaves `*port` unchanged, and no process from
      the call is still running (check it with the pid the script wrote); a script that prints a line and then exits
      without announcing fails the same way and returns promptly (it does not wait out `timeoutMs`); a nonexistent
      program fails with `cannot start <path>`.
- [x] End to end: a fake sidecar script announces the port of the fake HTTP server, and `ai::submitJob` +
      `ai::jobResult` then work through it (exactly two requests reach the fake).
- [x] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `AiSidecarClientTest`.

## Out of scope - do NOT touch
- Everything except the 6 files above: no GUI, no CLI action, no change to `Song`, `StemBundle`, `StemImport` or any
  other LMMS code, no change to the two CMake edits beyond what is written above.
- No other sidecar endpoint (`/health`, `GET /jobs`, cancel, events, models), no polling/progress helper, no job
  queue, no retry or backoff, no HTTP authentication, no proxy support beyond the one `QNetworkProxy::NoProxy` line
  above, no connection reuse tricks, no HTTP client configuration of any other kind.
- No finding of the sidecar program automatically (a configured path is the caller's business, later package), no
  settings/GUI, no Python, no test against the real sidecar.
- Nothing about the project file (`<aidata>`) or stems: `loadStemBundle` already covers the bundle.

## Git
- Branch `wp-1005-ai-sidecar-client-qt` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1005: AiSidecarClient - sidecar HTTP job client (submit, status, result) and launcher`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1005-ai-sidecar-client-qt.md` with the handoff
  filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Done 2026-11-29 on branch `wp-1005-ai-sidecar-client-qt`. The 6 source files are exactly the ones the spec lists;
no other file touched. All 8 acceptance criteria checked, evidence below.

### Build and unit tests

Command (final run; the `--out` form is AGENTS.md's rebuild of the same tree - the first, fresh run of the same
command without `--out` configured `build/lzb.4Udqew`):

```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test \
      --out build/lzb.4Udqew
100% tests passed, 0 tests failed out of 15
Total Test time (real) =  15.91 sec
```
(lz_build.sh prints the ctest summary into `<builddir>/lz_build.log` and exits 0; rerun twice, same result.)

Build warning-free: `grep -ci warning build/lzb.4Udqew/lz_build.log` -> `0`.

Full run of the new test binary (4 standalone runs; the shown one and 3 more were `23 passed, 0 failed`, no QWARN):

```
$ build/lzb.4Udqew/tests/AiSidecarClientTest
********* Start testing of AiSidecarClientTest *********
PASS   : AiSidecarClientTest::initTestCase()
PASS   : AiSidecarClientTest::testSubmitJobSuccess()
PASS   : AiSidecarClientTest::testSubmitJobFailureMessages()
PASS   : AiSidecarClientTest::testJobStatusPassesSnapshotThrough()
PASS   : AiSidecarClientTest::testJobStatusFailureMessages()
PASS   : AiSidecarClientTest::testJobStatusDoesNotFollowRedirects()
PASS   : AiSidecarClientTest::testJobResult()
PASS   : AiSidecarClientTest::testCannotReachDeadPort()
PASS   : AiSidecarClientTest::testRequestTimeouts()
PASS   : AiSidecarClientTest::testInvalidPortsSendNothing()
PASS   : AiSidecarClientTest::testBoundaryPortsAreSentTo()
PASS   : AiSidecarClientTest::testLauncherRecordsArgumentsAndEnvironment()
PASS   : AiSidecarClientTest::testLauncherFindsPortAmongOtherLines()
PASS   : AiSidecarClientTest::testLauncherSkipsInvalidAnnouncements()
PASS   : AiSidecarClientTest::testLauncherDigitsJoinUpAcrossReads()
PASS   : AiSidecarClientTest::testLauncherOpenDigitsAnnounceNothing()
PASS   : AiSidecarClientTest::testLauncherLastLineWithoutNewline()
PASS   : AiSidecarClientTest::testLauncherDeadlineIsOneDeadline()
PASS   : AiSidecarClientTest::testLauncherIgnoresStandardError()
PASS   : AiSidecarClientTest::testLauncherExitsWithoutAnnouncing()
PASS   : AiSidecarClientTest::testLauncherCannotStartProgram()
PASS   : AiSidecarClientTest::testEndToEndLaunchSubmitAndResult()
PASS   : AiSidecarClientTest::cleanupTestCase()
Totals: 23 passed, 0 failed, 0 skipped, 0 blacklisted, 16174ms
```

### Criteria -> tests (all in `tests/src/core/AiSidecarClientTest.cpp`)

1. one `POST /jobs`, `Content-Type: application/json`, body exactly the three keys, 202+`j7`, `*error` untouched:
   `testSubmitJobSuccess`.
2. 200 to submitJob, missing/typed/empty `job_id`, empty params sent as `{}`, `unknown_backend: no backend mockgen`,
   `invalid JSON from /jobs`: `testSubmitJobSuccess` + `testSubmitJobFailureMessages`.
3. snapshot passed through unchanged (nested, null progress), all mapped 4xx/5xx messages, non-JSON/empty bodies,
   302 not followed with exactly one request seen: `testJobStatusPassesSnapshotThrough`,
   `testJobStatusFailureMessages`, `testJobStatusDoesNotFollowRedirects`.
4. all `jobResult` rules incl. result-over-failed, non-object results, `*result` untouched on failure:
   `testJobResult`.
5. `cannot reach http://127.0.0.1:<port>/jobs[/j7]`, `sidecar request timed out after 400 ms` on all three
   functions, default call reports `... after 10000 ms`, invalid ports fail with `invalid sidecar port <port>`
   and send nothing, ports 1 and 65535 are sent to: `testCannotReachDeadPort`, `testRequestTimeouts`,
   `testInvalidPortsSendNothing`, `testBoundaryPortsAreSentTo`.
6. launcher: `serve --port 0` + environment recorded, port among other lines, invalid announcements skipped
   (`65535` and `1` accepted), digits joining up across reads, open digits announcing nothing, last line without
   newline, one-deadline semantics (fail at 1000 ms returning at ~1000 ms and leaving no process; succeed at
   6000 ms), stderr ignored (pid checked in /proc), prompt return when the process stops, `cannot start <path>`:
   the nine `testLauncher*` tests.
7. end to end, exactly two requests: `testEndToEndLaunchSubmitAndResult`.
8. see the build/test output above.

### Notes for later packages (no PROPOSE - everything stayed in scope)

- The moc pitfall from the task file is real: the test uses only escaped C++ strings, no raw string literals.
- Platform finding (cost some iteration): on this machine (aarch64, kernel 7.0.0-nvidia) `QTimer` wakeups fire a
  few percent early - a 10000 ms watchdog was observed firing at 9599 ms, a 400 ms one at 379 ms (measured with
  `QElapsedTimer` in the same scope). The request functions therefore enforce `timeoutMs` as a `QElapsedTimer`
  deadline and re-arm the watchdog until it has really passed; the launcher loop checks the same deadline before
  treating a wakeup as an expiry. One deadline from the send/start moment, unchanged semantics.
- The reusable fake (`FakeSidecar`: `QTcpServer` on 127.0.0.1, canned response per request, request log) must
  `abort()` its sockets in its destructor: a socket still connected when `~QTcpServer` runs emits
  `disconnected()` into already-destroyed members - it segfaulted (signal 11) before this was fixed. Later
  packages reusing this set-up should keep that destructor.
