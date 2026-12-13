---
id: WP-1086
title: "ACE Music generation - AceMusicClient (one song from a local ACE Music service, non-blocking), AceMusicService (start on demand, reuse, memory refusal, idle stop of a service we started) and `lmms ace-generate`"
phase: C
status: ready
depends_on: []
estimate_agent_hours: 4
human_review: none
touches: [include/AceMusicClient.h, src/core/AceMusicClient.cpp, include/AceMusicService.h, src/core/AceMusicService.cpp, src/core/CMakeLists.txt, src/core/main.cpp, tests/src/core/AceMusicClientTest.cpp, tests/src/core/AceMusicServiceTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
The owner wants song generation with **ACE Music V1 Flash** (a local text-to-music model) inside DhunZilla, ahead of
the copilot. ACE Music runs as its own local HTTP service (`acemusic serve`, loopback only, JSON). This package
builds the headless core: a client that makes one song and writes its WAV, a service manager that starts the
service on demand (or reuses a running one), refuses to start it when memory is short and stops a service it
started once it has been idle, and a command line `lmms ace-generate` that uses both. No GUI (a later package).

Existing code to read first and reuse (do not reimplement):
- `src/core/CopilotClient.cpp` / `include/CopilotClient.h` (WP-1066): how this fork does **non-blocking** HTTP -
  one `QNetworkAccessManager` owned by the object, `setProxy(QNetworkProxy::NoProxy)`, `ManualRedirectPolicy`,
  status from `HttpStatusCodeAttribute` (0 = no HTTP answer), a generation counter so a late reply of a dropped
  request stays silent, errors found before sending emitted through `QTimer::singleShot(0, ...)`.
  `tests/src/core/CopilotClientTest.cpp` has a fake `QTcpServer` you can copy.
- `src/core/AiSidecarClient.cpp` (`launchSidecar`): starting a program with `QProcess` (that one blocks; yours
  must not).
- `src/core/main.cpp`: how `copilot-context` / `copilot-ask` / `importstems` are added (first argument pass sets
  `coreOnly = true`; second pass parses and calls `usageError()`, which prints `\n<message>.\n\nTry ...`; a block
  after `ConfigManager::inst()->loadConfigFile(configFile)` does the work and returns without the GUI).
- `ConfigManager::inst()->value(section, key)` for the settings section.

### Verified facts (measured; do not re-derive)
ACE Music (sources read: its `docs/API.md`, `skills/acemusic/references/http-api.md` and `service.md`, its Rust
service `src/crates/acemusic`, `acemusic serve --help`; plus a real 60 s song run on the GX10, 2026-12-13):
- `GET /api/identity` answers `{"service": "acemusic", "version": "0.1.0"}` - it is how a client tells ACE Music
  from another program on the port.
- `GET /api/info` answers (among others) `readiness` (`warming`, `ready`, `failed`, or `cold`), `busy` (bool),
  `current`, `running` (array of song ids being generated), `queued` (array of ids).
- `POST /api/sessions` with a JSON body starts a song and answers `{"id": <32 hex chars>, "status", "options",
  "song", "batch"}`. Only `caption` is required. Other fields used here: `lyrics` (empty = instrumental),
  `duration` (seconds), `seed` (integer; missing = the service draws one), `bpm` (number), `keyscale` (text, e.g.
  `A minor`), `streaming` (`false` = render the audio once at the end), `abc` (**defaults to true** in the service:
  it writes a score first; the spike measured songs without it, so we send `false`).
- `GET /api/sessions/{id}/events?since=N` answers `{"events": [...], "status": <song status>}` with the events whose
  `seq` is **greater than** N (at most 256). Poll with N = the largest `seq` you have (0 at first). Every event has
  `event`, `seq`, `id`, `elapsed`. `lm_progress` events carry `stage` (`plan`, `abc` or `music`) and `tokens`:
  the tokens of the current pass so far - each one **replaces** the one before, never add them up (the plan stage
  can run two passes, the second restarting at 0). `error` events carry `message`. Unknown events: ignore.
  Song status: `created`, `queued`, `running`, `pausing`, `paused`, `stopped`, `complete`, `failed`.
- The music stage writes 25 tokens per second of song: the spike's 60 s song ended at 1499 music tokens.
- `GET /api/sessions/{id}/wav` answers the song as a WAV file (48 kHz stereo; the spike file was 24-bit), starting
  with the bytes `RIFF`. `POST /api/sessions/{id}/stop` with `{}` ends a song and keeps what was generated.
- `POST /api/shutdown` with `{}` answers 202 `{"shutting_down": true}`; the service has ended when its port refuses
  connections. Its own cleanup waits up to 30 s for its workers; SIGTERM triggers the same graceful cleanup.
- Error replies are `{"error": "<text>"}`: 400 (bad request), 404 (unknown song in a GET:
  `{"error": "unknown session or range"}`), 502 (a model process failed), **503** (models still loading or gone).
- `acemusic serve` flags used: `--models DIR` (holds `lm-int8/`, `dit/`, `decoder/` among others), `--port N`,
  `--out DIR` (song library; the service creates it), `--target <models>/lm-int8` (the int8 language model; `--precision int8` does NOT select it and cannot be combined with `--target`), `--staged` (unloads the language model before audio work; without it the service peaked at ~21 GB on the GX10),
  `--gpu-memory-utilization 0.06`, `--kv-cache-memory-bytes 2147483648` (2 GiB KV cache; 0.06 per the planner's
  real-run amendment below). Environment `ACEMUSIC_LOW_VRAM=1` and `ACEMUSIC_DECODER_HALF=1` were needed on the GX10.
- GX10 spike: a 60 s song took 67 s with the loop idle, 109 s with it busy; a cold model load took 75-155 s;
  MemAvailable bottomed at 5.5-6.4 GiB during a song with the local LLM loaded - hence the 8 GiB start margin.
- Planner amendment 2026-12-13 (real run): on this unified-memory machine CUDA's free memory equals the `MemFree:`
  line, not `MemAvailable:` (page cache does not count); vLLM refuses to start when CUDA free memory is below
  gpu-memory-utilization x total (0.10 x 121.6 GiB = 12.2 GiB). So the check reads `MemFree:` and the service is
  started with 0.06 (7.3 GiB; verified: a 20 s song generated with 0.06 next to the loaded local LLM).
- Planner amendment 2 2026-12-13 (real run): `--precision int8` loads the weightless `<models>/lm` folder, so every
  song failed with "model loading failed". The service is started with `--target <models>/lm-int8` instead (the two
  flags cannot be combined) and with `--staged` (without it the service took ~21 GB at warm-up and hit the memory
  guard; staged: ready with 7.0 GB still available, a 30 s song generated with 5.0 GB minimum available).
LMMS:
- **`lmms` makes itself a child subreaper** (`prctl(PR_SET_CHILD_SUBREAPER)` in `main.cpp`): a process started with
  `QProcess::startDetached()` from lmms is re-parented to lmms, and when it ends it stays a **zombie** until lmms
  exits - `kill(pid, 0)` still succeeds on it. A "has the process ended" check must therefore also treat a zombie
  (state `Z` in `/proc/<pid>/stat`, the field after the `)` that closes the command name) as ended.
- `QProcess::startDetached(qint64* pid)` (member form, Qt 5.10+) honours `setProgram`, `setArguments`,
  `setProcessEnvironment`, `setStandardInputFile`, `setStandardOutputFile`, `setStandardErrorFile`. A program whose
  exec fails (e.g. a script with a missing interpreter) makes it return false.
- `lmms --config FILE <action>` loads FILE instead of `~/.lmmsrc.xml` (before your block runs); a section is an
  element with attributes, e.g. `<acemusic program="..." models="..." port="..." out="..."/>`.
- `ConfigManager` prints `QDir::mkpath: Empty or null file name` on stderr in a bare environment; that line is not
  yours and is ignored.

## Spec - normative (this task file is the contract)

### Files (these 9 files, plus the task file; stage no others)
- `include/AceMusicClient.h` (new, include guard `LMMS_ACE_MUSIC_CLIENT_H`), `src/core/AceMusicClient.cpp` (new).
- `include/AceMusicService.h` (new, include guard `LMMS_ACE_MUSIC_SERVICE_H`), `src/core/AceMusicService.cpp` (new).
  A GPL header naming the file; everything in `namespace lmms`; classes `LMMS_EXPORT`.
- `src/core/CMakeLists.txt`: two added lines `	core/AceMusicClient.cpp` and `	core/AceMusicService.cpp`, each once, at
  their sorted place (before `core/AiJobRecords.cpp`).
- `src/core/main.cpp`: the actions below.
- `tests/src/core/AceMusicClientTest.cpp`, `tests/src/core/AceMusicServiceTest.cpp` (new): QtTest classes
  `AceMusicClientTest` and `AceMusicServiceTest`, `QTEST_GUILESS_MAIN`.
- `tests/CMakeLists.txt`: two added lines `	src/core/AceMusicClientTest.cpp` and `	src/core/AceMusicServiceTest.cpp`,
  each once, at their sorted place (before `src/core/AiDataTest.cpp`).
(+ `TASKS/WP-1086-ace-music-client-service.md` with the Handoff report filled.)
`AceMusicClient.cpp` and `AceMusicService.cpp` write nothing to any output (no `qDebug`, `qWarning`, `qInfo`,
`qCritical`, `printf`/`fprintf`, `std::cout`/`std::cerr`, `puts`) and **never block**: none of `QEventLoop`,
`processEvents`, `waitForReadyRead`, `waitForFinished`, `waitForStarted`, `waitForBytesWritten`, `sleep(`,
`usleep`, `msleep` may appear in them. Everything is driven by the event loop (replies, `QTimer`). No new
dependency (Qt Network is linked). Only 127.0.0.1 is contacted.

### AceMusicClient - interface (exact)
```cpp
namespace lmms {
struct LMMS_EXPORT AceMusicRequest
{
	QString caption;
	QString lyrics;
	int duration = 30;   // seconds, 10..600
	int seed = -1;       // below 0: not sent
	int bpm = 0;         // 0 (or below): not sent
	QString keyscale;    // empty: not sent
};
class LMMS_EXPORT AceMusicClient : public QObject
{
	Q_OBJECT
public:
	static constexpr int PollIntervalMs = 500;
	explicit AceMusicClient(QObject* parent = nullptr);
	~AceMusicClient() override;
	void setBaseUrl(const QString& url);   // default "http://127.0.0.1:23765"
	QString baseUrl() const;
	void setRequestTimeout(int ms);         // default 60000
	int requestTimeout() const;
	bool generate(const AceMusicRequest& request, const QString& outWavPath);
	void cancel();
	bool isBusy() const;
signals:
	void progress(const QString& stage, double fraction);
	void finished(const QString& path);
	void failed(const QString& message);
};
}
```
- `setBaseUrl(url)` stores `url.trimmed()` with every trailing `/` removed; `baseUrl()` returns that (the *base*,
  `<base>` below). Example: `http://127.0.0.1:5000//` -> `http://127.0.0.1:5000`.
- **One song at a time:** `generate()` while busy returns `false` and does nothing else (no request, no signal; the
  running song goes on). Otherwise it returns `true`, `isBusy()` is true until the song's one signal was emitted or
  until `cancel()`.
- **Exactly one ending signal per accepted `generate()`**: `finished(path)` or `failed(message)` - none for a
  client destroyed while busy. **Never from inside `generate()` or `cancel()`**: an error found before sending is
  emitted from the event loop (`QTimer::singleShot(0, ...)`). After the ending signal nothing more is emitted for
  that song and no further request is sent for it (no more polls). The client can `generate()` again (also from a
  slot connected to the ending signal).
- **Before anything is sent**, in this order (the first that applies is the only error; nothing is sent):
  1. `request.caption.trimmed()` empty -> `No caption given`
  2. `duration` below 10 or above 600 -> `Invalid duration: <duration>` (e.g. `Invalid duration: 601`); 10 and 600
     are accepted.
  3. a file or folder already exists at `outWavPath` -> `Output file exists: <outWavPath>` (AI output is always a NEW
     file; an existing file is never touched).
- **Requests, in this order** (all to `<base>`, `Content-Type: application/json` on the POSTs, bodies compact JSON):
  1. `GET <base>/api/identity`.
  2. `POST <base>/api/sessions` with body keys exactly: `caption` (as given), `lyrics` (as given, `""` when empty),
     `duration` (integer), `streaming` (`false`), `abc` (`false`), plus `seed` (integer) only when `seed >= 0`, `bpm`
     (integer) only when `bpm > 0`, `keyscale` only when not empty. No other key.
  3. `GET <base>/api/sessions/<id>/events?since=<N>` - the first right after the create reply with N = 0; each next
     one `PollIntervalMs` (500 ms) after the previous events reply arrived, with N = the largest `seq` received so far.
  4. when an events reply has status `complete`: at once `GET <base>/api/sessions/<id>/wav`.
- **Every reply** is judged in this order (first that applies; then the song ends with that `failed` text):
  1. no answer within `requestTimeout()` ms of sending that request -> abort it, `ACE Music did not answer within <ms> ms`
     (each request has its own deadline; a value below 1 means no deadline).
  2. no HTTP answer (status 0: refused, closed without an answer) -> `ACE Music is not running at <base>`
  3. identity only: HTTP status not 200, or the body is not a JSON object whose `service` is the string `acemusic`
     -> `Not an ACE Music service at <base>` (nothing else is sent).
  4. status 503 -> `ACE Music is still loading its models`
  5. any other status not 200 -> `ACE Music failed: <error>` where `<error>` is the body's `error` string when the body
     is a JSON object with a non-empty string `error`, else `HTTP <status>` (e.g. `ACE Music failed: HTTP 500`).
  6. status 200 but unusable -> `ACE Music failed: invalid reply`: create reply without a non-empty string `id`;
     events reply without an `events` array or without a string `status`; wav body not starting with `RIFF`.
- **An events reply** (status 200, usable) is handled in this order:
  1. its events in order: `seq` raises N; an `error` event with a non-empty `message` becomes the song's last error
     message; each `lm_progress` event whose `stage` is a string emits `progress(stage, fraction)` once, where for
     stage `music` fraction = `tokens / (duration * 25.0)` clamped to [0, 1] (the request's duration) and for every
     other stage 0.0. (1499 tokens of a 60 s song -> 0.99933..; 750 -> 0.5.) Events of other kinds emit nothing.
     If a slot connected to `progress` calls `cancel()`, nothing further of that reply is handled.
  2. then its `status`: `complete` -> fetch the WAV; `failed` -> `Song failed: <last error message>`, or exactly
     `Song failed` when no error event with a message was received (in any earlier reply either); `stopped` ->
     `Song stopped`; `paused` -> `Song paused`; any other status -> poll again in 500 ms.
- **The WAV**: the body is written to `outWavPath` atomically (`QSaveFile`: written fully or not at all); if that
  fails (e.g. its folder does not exist) -> `Could not write <outWavPath>`. Success: `finished(outWavPath)` (the
  path exactly as given).
- **`cancel()`** on an idle client does nothing. On a busy one: `isBusy()` is false at once, the running request is
  aborted, no more polls; if the song id is known, one `POST <base>/api/sessions/<id>/stop` with body `{}` is sent
  (its reply is ignored); if the create request was in flight, the client waits for its reply silently and, if it
  names an `id`, posts that song's `/stop` (nothing else is requested or emitted for it); then, from the event loop,
  exactly one `failed("Cancelled")`. A second `cancel()` does nothing. `generate()` may be called right after
  `cancel()`; the new song is unaffected by the old one.
- **Destroying a busy client** aborts its requests and emits nothing (no `Cancelled`, no `/stop`).

### AceMusicService - interface (exact)
```cpp
namespace lmms {
struct LMMS_EXPORT AceMusicSettings
{
	QString program;
	QString models;
	int port = 23765;
	QString out;
	int idleSeconds = 600;
	int startTimeoutSeconds = 300;
	QString meminfoPath = QStringLiteral("/proc/meminfo");
	int shutdownGraceSeconds = 45;
	int terminateGraceSeconds = 5;
	static AceMusicSettings fromEnvironment();
	QString baseUrl() const;   // "http://127.0.0.1:<port>"
};
class LMMS_EXPORT AceMusicService : public QObject
{
	Q_OBJECT
public:
	explicit AceMusicService(const AceMusicSettings& settings, QObject* parent = nullptr);
	~AceMusicService() override;
	bool ensureRunning();
	bool isOwned() const;
	qint64 servicePid() const;
	QString logPath() const;          // "<out>/dhunzilla-acemusic.log"
	QStringList lastOutput() const;
	bool shutdown();
	void watch(qint64 pid);
signals:
	void ready();
	void failed(const QString& message);
	void stopped();
};
}
```
**`fromEnvironment()`** - each value from its environment variable when that is set and not empty, else from
`ConfigManager::inst()->value("acemusic", <key>)` when not empty, else the default:
| field | variable | config key | default |
| --- | --- | --- | --- |
| program | `DZ_ACEMUSIC` | `program` | empty |
| models | `DZ_ACEMUSIC_MODELS` | `models` | empty |
| port | `DZ_ACEMUSIC_PORT` | `port` | 23765; a value that is not an integer gives 0 (e.g. `abc` -> 0) |
| out | `DZ_ACEMUSIC_OUT` | `out` | `QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/dhunzilla/acemusic"` |
| idleSeconds | `DZ_ACEMUSIC_IDLE_SECONDS` | - | 600; anything but a positive integer (`0`, `x1`) gives 600 |
| startTimeoutSeconds | `DZ_ACEMUSIC_START_TIMEOUT` | - | 300; anything but a positive integer gives 300 |
| meminfoPath | `DZ_ACEMUSIC_MEMINFO` | - | `/proc/meminfo` |
`shutdownGraceSeconds` (45) and `terminateGraceSeconds` (5) have no variable (tests set the fields).

**`ensureRunning()`** returns `false` and does nothing while an earlier `ensureRunning()` of this object has not
yet ended in its signal (or while `watch()`/`shutdown()` runs); otherwise `true`, and ends in exactly one `ready()`
or `failed(message)`, never emitted from inside `ensureRunning()`. Steps, in this order:
1. port below 1 or above 65535 -> `Invalid ACE Music port: <port>` (e.g. `Invalid ACE Music port: 65536`).
2. `GET <baseUrl>/api/identity` (deadline 2000 ms):
   - HTTP 200 with a JSON object whose `service` is `acemusic` -> **reuse**: go to step 6. The service is ours
     (`isOwned()`) only if this object started it and that process is still running; otherwise not ours.
   - connection refused -> nothing listens: go on with step 3.
   - anything else (another HTTP answer, a different `service`, no answer within 2000 ms) ->
     `Port <port> is used by another program`.
3. program: empty -> `ACE Music program not set`; not an existing executable file (missing, a folder, no execute
   permission) -> `ACE Music program not found: <program>`.
4. models: empty -> `ACE Music models not set`; not a folder holding the folders `lm-int8`, `dit` and `decoder` ->
   `ACE Music models not found: <models>`.
5. memory: read `meminfoPath`; the line starting with `MemFree:` gives n kB. File unreadable or no such line ->
   `Could not read free memory from <meminfoPath>`. n < 8388608 (8 GiB) -> `Not enough free memory for ACE Music
   (<g> GiB free, 8 GiB needed)` with `<g>` = n / 1048576 **rounded down** to one decimal, printed with one decimal
   (8388607 kB -> `7.9`, 6815744 -> `6.5`, 0 -> `0.0`). Exactly 8388608 kB is enough. Nothing is started, no file
   is written.
   Then **start**: create `<out>` (with parents), empty `logPath()` (truncate), and start the program **detached**
   (`QProcess::startDetached(&pid)`) with arguments exactly
   `serve --models <models> --port <port> --out <out> --target <models>/lm-int8 --gpu-memory-utilization 0.06 --kv-cache-memory-bytes 2147483648 --staged`,
   the environment of lmms plus `ACEMUSIC_LOW_VRAM=1` and `ACEMUSIC_DECODER_HALF=1`, standard input from the null
   device and standard output **and** standard error both appended to `logPath()`. Start failure ->
   `ACE Music did not start: could not run <program>`. Success: the service is ours, `servicePid()` = its pid.
6. **readiness**: `GET <baseUrl>/api/info` at once, then 2000 ms after each previous answer or failure (deadline 2000
   ms each), counting from the start of this step a limit of `startTimeoutSeconds`. Per poll, in this order:
   - status 200 and `readiness` `ready` -> `ready()`.
   - status 200 and `readiness` `failed` -> `ACE Music did not start: model loading failed`
   - ours and its process has ended (also a zombie, see Verified facts) -> `ACE Music did not start: the service exited`
   - the limit has passed -> `ACE Music did not start: not ready after <startTimeoutSeconds> s`
   - otherwise (`warming`, `cold`, refused, ...) poll again.
   On `model loading failed` and on the timeout a service that is **ours** gets SIGTERM (and is no longer ours); a
   service we did not start is **never** signalled or shut down.
- `isOwned()`: true while this object started (or `watch()`es) a service that has not been stopped by it.
  `servicePid()`: its pid while owned, else 0.
- `lastOutput()`: the last at most 20 lines of `logPath()` (split at `\n`, trailing empty lines dropped), oldest
  first; an empty list when there is no log.
- **`shutdown()`**: not owned -> returns `false`, sends nothing. Owned -> returns `true`: `POST <baseUrl>/api/shutdown`
  with `{}` (reply ignored), then check every 250 ms whether the process has ended; still running
  `shutdownGraceSeconds` after the request -> SIGTERM; still running `terminateGraceSeconds` after that -> SIGKILL.
  Ends with `stopped()` (when the process is gone, or right after the SIGKILL); afterwards not owned.
- **`watch(pid)`** (used by the watcher process, below): from now on the process `pid` is our service on
  `settings.port` (owned). Poll `GET <baseUrl>/api/info` at once and then 2000 ms after each answer or failure. At
  each poll: if the process has ended -> `stopped()` (no shutdown request). The service is *idle* at a poll when the
  answer is HTTP 200 with `busy` false and `running` and `queued` empty (missing arrays count as empty) - and also
  when the poll got no answer while the process runs. A busy poll (`busy` true, or a song in `running` or in
  `queued`) ends the idle stretch. When a poll finds the service idle and the current idle stretch (since its first
  idle poll) has lasted `idleSeconds` -> `shutdown()` (which ends in `stopped()`).
- The destructor never stops, signals or shuts down a service (ours included) and emits nothing.

### CLI (src/core/main.cpp)
```
lmms ace-generate --caption TEXT -o OUT.wav [--lyrics FILE] [--duration S] [--seed N] [--bpm N] [--key TEXT]
lmms ace-watch <port> <pid>
```
Both run WITHOUT the GUI (first pass sets `coreOnly = true`) and without the engine (no `Engine::init`).
**ace-generate** arguments: every option takes the next argument as its value; options come in any order and run
to the end of the command line; a repeated option: unspecified. Checked while reading them, in the order they
appear (pass these strings to `usageError` WITHOUT a final period - it adds `.`; exit 1, nothing on stdout):
- `--caption` with a missing value or one that is empty/only blanks -> `No caption specified`
- `-o` missing value or empty -> `No output file specified`; a value not ending in `.wav` (case-insensitive) ->
  `Output file must end in .wav`
- `--lyrics` missing value or empty -> `No lyrics file specified`
- `--duration` missing, not an integer, or outside 10..600 -> `Invalid duration (10-600)`
- `--seed` missing, not an integer (`int`), or negative -> `Invalid seed (0-2147483647)`
- `--bpm` missing, not an integer, or outside 30..300 -> `Invalid BPM (30-300)`
- `--key` missing value or empty/only blanks -> `No key specified`
- any other argument -> `Invalid option <argument>` (e.g. `Invalid option --tempo`)
After all options: no `--caption` -> `No caption specified`; no `-o` -> `No output file specified`.
Defaults: duration 30, seed and bpm not sent, keyscale not sent, lyrics empty.
Then, in this order, each failure printing exactly one line `<message>` on **stderr** and exiting 1:
1. `--lyrics FILE` given and FILE is not a readable file (missing, a folder) -> `Could not read <FILE>`; else its
   bytes as UTF-8 are the lyrics (unchanged).
2. something exists at OUT -> `Output file exists: <OUT>`
3. `AceMusicSettings::fromEnvironment()`, an `AceMusicService`, `ensureRunning()`; on `failed(message)`: print
   `<message>`, then each line of `lastOutput()` on its own line prefixed with two spaces, exit 1.
4. on `ready()`: if the service `isOwned()`, start a **watcher**: `QProcess::startDetached` of
   `QCoreApplication::applicationFilePath()` with arguments `ace-watch <port> <servicePid()>`, its standard input,
   output and error all the null device (so it never holds this command's pipes). Then an `AceMusicClient` with
   `setBaseUrl(settings.baseUrl())` and `generate(request, OUT)`.
5. each `progress(stage, fraction)` prints on stdout the line `<stage> <fraction with exactly 2 decimals>` (e.g.
   `music 0.50`), but only when that line differs from the previous printed progress line; flush after each.
6. `finished`: print `Wrote <OUT>` on stdout, exit 0. `failed(message)`: print `<message>` on stderr, exit 1.
ace-generate never shuts the service down itself; it waits in a local `QEventLoop` (the classes never do) and
destroys the service and client objects before deleting the application.
**ace-watch** `<port> <pid>`: port an integer 1..65535 and pid a positive integer, else
`usageError("Invalid ace-watch arguments")` (exit 1). Otherwise `fromEnvironment()` settings with `port` replaced,
`watch(pid)`, wait for `stopped()`, exit 0, printing nothing. It is not listed in `--help`.
`lmms --help` lists, directly ABOVE the `resave` line, exactly:
`  ace-generate --caption TEXT -o OUT.wav [--lyrics FILE] [--duration S] [--seed N] [--bpm N] [--key TEXT]  Make a song with the local ACE Music service`

### Your own tests (required)
`AceMusicClientTest`: an in-process fake service (`QTcpServer` on 127.0.0.1 that records each request and answers
scripted replies per path) - success writes the exact bytes and emits the fractions, the request body, `since`,
503 text, `Song failed: ...`, wrong identity, refused connection, cancel posts `/stop` and emits `Cancelled` once.
`AceMusicServiceTest`: reuse of a running (fake) service, the memory refusal through a meminfo file you write,
program/models not found, port used by another program, and a start of a fake program (a small script you write
into a `QTemporaryDir`) checking its arguments, environment and `lastOutput()`. No test may use the network beyond
127.0.0.1, the real ACE Music program or its models.

## Acceptance criteria
- [ ] Against a fake service you run yourself (e.g. a 60-line Python `http.server` program taking the `serve` flags
      above), `lmms ace-generate --caption "..." -o /tmp/x.wav --duration 12 --seed 5 --bpm 120 --key "A minor"
      --lyrics FILE` started by `DZ_ACEMUSIC=<fake>` prints its progress lines and `Wrote ...`, exit 0; paste the
      output, the arguments the fake received and the body of its `POST /api/sessions`.
- [ ] A second run reuses the service (one start only); with `DZ_ACEMUSIC_IDLE_SECONDS=10` the service is gone about
      10 s after the last song (paste `ps` before/after); a service started by hand is never stopped.
- [ ] `DZ_ACEMUSIC_MEMINFO` pointing at a file with `MemFree: 8388607 kB` prints
      `Not enough free memory for ACE Music (7.9 GiB free, 8 GiB needed)` and starts nothing.
- [ ] Every CLI error above exits 1 with its exact message (paste them); `lmms --help` shows the new line.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including both new tests.

## Real-run bar
Gate needs-run: the planner runs the built commit's `lmms ace-generate` against the real ACE Music service on the
GX10 (program `<workspace>/ace-spike/src/target/release/acemusic`, models `<workspace>/ace-spike/models`) on 3 fixed
prompts frozen by the planner in agent-build-kit/loop-lmms/e2e/bars/WP-1086.PROMPTS before scoring (different
lengths, one with --bpm/--key, one with lyrics) - this is the hold-out set: never used while drafting or
implementing. PASS when 3/3 give exit 0 and a readable 48 kHz stereo WAV (the service's own sample rate, read as
written, no resampling) of the requested length (+-1 s) that is not silent, the first song starts the service and
the others reuse it, a service started by hand is reused and not stopped, the service ace-generate started is gone
after the idle timeout (test override `DZ_ACEMUSIC_IDLE_SECONDS`), and a low-memory condition (meminfo override
`DZ_ACEMUSIC_MEMINFO`) gives the exact refusal text and starts nothing. The planner runs this; the implementer does
not start the real service or generate a song.

## Out of scope - do NOT touch
- Everything except the 9 files above: no GUI, no menu, no settings dialog, no `ConfigManager` change (only
  `value()` reads), no import of the WAV into a project, no retake/pause/resume, no streaming playback, no
  `/api/settings`, no model download, no retries, no Windows process handling beyond compiling (guard POSIX calls
  with `#ifndef LMMS_BUILD_WIN32`).

## Git
- Branch `wp-1086-ace-music-client-service` from `main`. Commit:
  `WP-1086: ACE Music client, service manager and lmms ace-generate`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1086-ace-music-client-service.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was done
- `AceMusicClient` (non-blocking, one `QNetworkAccessManager`, per-request deadline timer owned by the reply, generation counter for stale replies, `QSaveFile` write, cancel posts `/stop`, a create request in flight is waited for silently and its song stopped).
- `AceMusicService` (reuse via `/api/identity`, program/models/memory checks, `QProcess::startDetached(&pid)` into the log, readiness polling, `shutdown()` with request -> SIGTERM -> SIGKILL, `watch(pid)` idle logic, zombie-aware process check via `/proc/<pid>/stat`).
- `main.cpp`: `ace-generate` and `ace-watch` (first pass sets `coreOnly` and stops scanning, so values such as a caption `--help` are not taken for global options), help line above `resave`.
- Two test files (18 + 18 cases) with in-process fake `QTcpServer` services and a shell script as fake program (QTemporaryDir); no real ACE Music program, no network beyond 127.0.0.1.

### Decisions
- Fake-service request lines include ` HTTP` so that routes such as `POST /api/sessions HTTP` do not also match `/api/sessions/<id>/stop`.
- If a file appears at the output path while the song is made, the WAV is not written and the song fails with `Output file exists: <path>` (an existing file is never touched).
- `shutdown()` while `ensureRunning()` is still running ends that call with `failed("ACE Music did not start: shut down")` from the event loop; non-200 `/api/info` answers in `watch()` neither count as idle nor reset the idle stretch.
- Replies are read only when still open (an aborted reply gives no "device not open" warning).

### Acceptance (fake service `<scratchpad>/wp1086-fake/fake_acemusic.py`, a Python http.server taking the `serve` flags)
Build: `lz_build.sh ... --test --out .../b1086` -> 0 warnings; `QT_QPA_PLATFORM=offscreen ctest`: `100% tests passed, 0 tests failed out of 56` (AceMusicClientTest and AceMusicServiceTest included).

1. `DZ_ACEMUSIC=<fake> ... lmms ace-generate --caption "calm piano" -o x.wav --duration 12 --seed 5 --bpm 120 --key "A minor" --lyrics lyr.txt`:
```
plan 0.00
music 0.50
music 1.00
Wrote .../x.wav          (exit 0)
```
   Arguments the fake received: `serve --models <models> --port 34561 --out <out> --target <models>/lm-int8 --gpu-memory-utilization 0.06 --kv-cache-memory-bytes 2147483648 --staged`, env `ACEMUSIC_LOW_VRAM`/`ACEMUSIC_DECODER_HALF` = `1`/`1`.
   Body of `POST /api/sessions`: `{"abc":false,"bpm":120,"caption":"calm piano","duration":12,"keyscale":"A minor","lyrics":"line one\nline two\n","seed":5,"streaming":false}`
2. Second run: exit 0, the fake's start log still had exactly one start. With `DZ_ACEMUSIC_IDLE_SECONDS=10`: song ended 15:20:36, `ps before` showed the fake service (pid 873277) and `lmms ace-watch 34570 873277`; both gone at 15:20:47 (`ps after` empty, one `/api/shutdown` received). A service started by hand (`fake_acemusic.py serve --port 34571`) was reused (`Wrote ...y.wav`), no watcher was started, and 14 s later it was still running (I killed it by pid).
3. `DZ_ACEMUSIC_MEMINFO` with `MemFree: 8388607 kB`: stderr `Not enough free memory for ACE Music (7.9 GiB free, 8 GiB needed)`, exit 1, the `--out` dir was not created, nothing started.
4. CLI errors (all exit 1, nothing on stdout): `No caption specified` (none / blank caption), `No output file specified` (also after `-o` without value), `Output file must end in .wav`, `No lyrics file specified`, `Invalid duration (10-600)` (9, missing), `Invalid seed (0-2147483647)` (-1), `Invalid BPM (30-300)` (301), `No key specified` (blank), `Invalid option --tempo`; each printed by `usageError` as `<message>.`. Runtime: `Could not read /nonexistent`, `Output file exists: <path>` (exit 1), `ace-watch 0 1` -> `Invalid ace-watch arguments.` (exit 1). `lmms --help` line 15: `  ace-generate --caption TEXT -o OUT.wav ... Make a song with the local ACE Music service`, directly above `resave`.
5. Warning-free build and all unit tests: see above.

No criterion unmet. The real ACE Music service was never started.
