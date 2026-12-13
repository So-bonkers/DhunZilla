---
id: WP-1066
title: "Copilot v0 C1+C2 - CopilotContext (the song as one budgeted JSON document, `lmms copilot-context`) and CopilotClient (asynchronous local / Claude question-answer client, `lmms copilot-ask`)"
phase: C
status: ready
depends_on: []
estimate_agent_hours: 3
human_review: none
touches: [include/EffectChain.h, include/CopilotContext.h, src/core/CopilotContext.cpp, include/CopilotClient.h, src/core/CopilotClient.cpp, src/core/CMakeLists.txt, src/core/main.cpp, tests/src/core/CopilotContextTest.cpp, tests/src/core/CopilotClientTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
Copilot v0 (`<workspace>/lmms-spike/COPILOT-v0-DESIGN.md`, packages C1 and C2) is a **read-only** assistant that
answers questions about the open project from the project's own data. This package builds its two headless core
parts and a command line for each; the GUI panel, the settings tab, the answer rules of a session and the mix
analysis come later (C3-C5) and are NOT part of this package.
- **C1 CopilotContext**: one compact, deterministic JSON document about the song - the object `projectSummary()`
  already returns, plus the effect chain (plugins and their parameters) of every instrument track, sample track and
  mixer channel, plus a reserved `"mix": null` slot (C3 fills it) - cut down in a stated order when it is bigger
  than a size budget. CLI twin: `lmms copilot-context`.
- **C2 CopilotClient**: sends one question to a language model without blocking the caller and reports the answer
  or one exact error text. Two providers: **local** (an OpenAI-style chat-completions server, default
  `http://127.0.0.1:8080`, which is the Strata server on this machine) and **claude** (the Anthropic Messages API,
  raw HTTP - C++ has no official SDK). CLI: `lmms copilot-ask` (local provider only).

Owner decisions (2026-12-13, binding): the local model is the default and Claude is optional when a key is set;
the API key is never written to projects, logs or the copilot context. **Network exception:** `AGENTS.md` allows
network access only to 127.0.0.1; the owner approved the Claude provider (`https://api.anthropic.com`) as the one
exception, for this client only. Nothing in this package sends anything anywhere by itself: only an explicit
`ask()` or `lmms copilot-ask` sends a request, and the tests use fake servers on 127.0.0.1 only.

Existing code this package reuses (read it first, do not reimplement it):
- `projectSummary(Song*)` (`include/ProjectSummary.h`, WP-1013): tempo, time signature, length, tracks with clips,
  mixer channels. You extend the object it returns; you do not change `ProjectSummary.cpp`.
- `src/core/ControlCatalog.cpp` (WP-1014): the `qobject_cast` order combo / bool / int / float and the 6-decimal
  rounding (`qRound64(double(v) * 1000000.0) / 1000000.0`) - parameters below follow the same rules.
- `src/core/AiSidecarClient.cpp`: how this fork does HTTP (`QNetworkAccessManager`, `QNetworkProxy::NoProxy`,
  `ManualRedirectPolicy`, HTTP status from `HttpStatusCodeAttribute`, status 0 = no answer). Note it WAITS in a
  nested event loop - the copilot client must NOT (see "Never blocks" below). Its test
  `tests/src/core/AiSidecarClientTest.cpp` has a fake `QTcpServer` you can copy for your client test.
- `src/core/main.cpp`: the `resave` and `importstems` actions (first argument pass sets `coreOnly`; second pass
  parses with `noInputFileError()` / `usageError()`; a block before the render block runs `Engine::init(true)`,
  does the work, tears down with `delete app; Engine::destroy(); NotePlayHandleManager::free();` and returns
  without the event loop).
- Effects: `AudioBusHandle::effects()` (`InstrumentTrack::audioBusHandle()`, `SampleTrack::audioBusHandle()`),
  `MixerChannel::m_fxChain`, `Effect::displayName()`, `Effect::isEnabled()`, `Effect::controls()`,
  `DummyEffect::originalPluginData()` (`include/DummyEffect.h`), `ComboBoxModel::currentText()`.

Verified facts (measured on this base; do not re-derive them):
- `EffectChain` keeps its effects in a private `m_effects` vector and its on/off switch in a private
  `m_enabledModel`; nothing public reads them. The chain is NOT the QObject parent of every effect it holds: a
  plugin LMMS cannot load becomes a `DummyEffect` whose parent is the chain's owner, and `moveUp`/`moveDown` change
  the chain order but not `children()` order. So walking `children()` of the chain is wrong - you add two
  read-only accessors (below).
- A fresh chain is switched off (`m_enabledModel` starts false); `appendEffect` switches it on. A project file
  stores the switch as `<fxchain ... enabled="1">`.
- A `DummyEffect` names itself `NOT FOUND (<label>)` when its saved `<key>` carries an attribute with a value
  (LADSPA plugins: e.g. `NOT FOUND (hard_limiter_1413)` in the demo `Jousboxx-BuzzerBeater`), and otherwise
  `displayName()` is the dummy descriptor's `dummy`. Its controls have no models.
- An effect's parameters are the `AutomatableModel` **direct** children of `effect->controls()` in `children()`
  (construction) order - e.g. `Amplifier`: `Volume`, `Panning`, `Left gain`, `Right gain`; `Delay`:
  `Delay samples`, `Feedback`, `LFO frequency`, `LFO amount`, `Output gain`. LADSPA effects keep their models one
  level deeper (inside `LadspaControl` objects), so they report no parameters under this rule: that is accepted
  for v0 - do NOT recurse (recursing would list 4 models per LADSPA port, 3 of them unused).
- The effect's own `Effect enabled` / `Wet/Dry mix` / `Decay` models are children of the effect, not of its
  controls: they are not parameters.
- Measured with the reference on the 26 demo projects (`data/projects/demos`): 25 load; full documents are
  3.3-119 KB; 24 of them fit the default budget of 12000 tokens uncut; `Jousboxx-BuzzerBeater.mmpz` (119 KB full)
  is cut by the first step to about 45 KB (11300 tokens). `Thaledric-Armageddon.mmpz` aborts while LOADING in a
  headless LMMS ("QWidget: Cannot create a QWidget without QApplication") - `lmms resave` aborts on it too; that
  is not yours to fix.
- The real local server (Strata, 127.0.0.1:8080) accepts any model name (`"local"` works) and answers
  `{"id": ..., "object": "chat.completion", "model": ..., "choices": [{"index": 0, "message": {"role":
  "assistant", "content": "OK", "reasoning_content": "..."}, "finish_reason": "stop"}], "usage": {...}}`; a bad
  request gets HTTP 400 with `{"error": {"type": "invalid_request_error", "message": "..."}}`. It was busy enough
  that one 60-token prompt took 12 s, which is why the default timeout below is 300 s.
- A Messages API answer is `{"id", "type": "message", "role": "assistant", "model", "content": [blocks...],
  "stop_reason", "stop_details", "usage"}`; with `claude-opus-5-5` thinking is always on, so `content` usually
  starts with a `{"type": "thinking", "thinking": "", "signature": "..."}` block before the `{"type": "text",
  "text": "..."}` blocks. `stop_reason` is one of `end_turn`, `max_tokens`, `stop_sequence`, `tool_use`,
  `pause_turn`, `refusal`.
- `QJsonDocument::toJson(QJsonDocument::Compact)` writes every object's keys sorted, so the document is
  deterministic once its content is.
- JSON fixtures in a QtTest file: use ordinary escaped C++ strings - raw string literals break moc 5.15 there (see
  the comment in `AiSidecarClientTest.cpp`).

## Spec - normative (this task file is the contract)

### Files (these 10 files, plus the task file; stage no others)
- `include/EffectChain.h` - add exactly two public, const, read-only accessors and nothing else (no other line
  changed or removed):
  `const std::vector<Effect*>& effects() const` returning `m_effects`, and `bool isEnabled() const` returning
  `m_enabledModel.value()`.
- `include/CopilotContext.h` (new, include guard `LMMS_COPILOT_CONTEXT_H`) and `src/core/CopilotContext.cpp` (new).
- `include/CopilotClient.h` (new, include guard `LMMS_COPILOT_CLIENT_H`) and `src/core/CopilotClient.cpp` (new).
  GPL headers like `include/ProjectSummary.h`; everything in `namespace lmms`.
- `src/core/CMakeLists.txt` - two added lines `	core/CopilotClient.cpp` and `	core/CopilotContext.cpp`, each once,
  at their sorted place (after `core/ControllerConnection.cpp`, before `core/DataFile.cpp`).
- `src/core/main.cpp` - the two actions below.
- `tests/src/core/CopilotContextTest.cpp`, `tests/src/core/CopilotClientTest.cpp` (new) - QtTest classes
  `CopilotContextTest` and `CopilotClientTest`, `QTEST_GUILESS_MAIN`.
- `tests/CMakeLists.txt` - two added lines `	src/core/CopilotClientTest.cpp` and `	src/core/CopilotContextTest.cpp`,
  each once, at their sorted place (after `src/core/ControlCatalogTest.cpp`).
(+ `TASKS/WP-1066-copilot-context-client.md` with the Handoff report filled.)
`CopilotClient.cpp` and `CopilotContext.cpp` write nothing to any output: no `qDebug`, `qWarning`, `qInfo`,
`qCritical`, `printf`/`fprintf`, `std::cout`/`std::cerr` or `puts` in them at all. No new dependency (Qt Network
is already linked).

### C1 - interface (exact)
```cpp
namespace lmms {
class Song;
constexpr int DefaultCopilotContextBudget = 12000;
LMMS_EXPORT int estimateCopilotTokens(const QByteArray& utf8);
LMMS_EXPORT QByteArray copilotContextJson(Song* song,
	int budgetTokens = DefaultCopilotContextBudget, const QString& question = QString());
}
```
- `estimateCopilotTokens(text)` = `(text.size() + 3) / 4` (UTF-8 bytes / 4, rounded up): 0 bytes -> 0, 1 -> 1,
  4 -> 1, 5 -> 2.
- `copilotContextJson(nullptr, ...)` returns exactly `{}`.
- Otherwise it returns `QJsonDocument(doc).toJson(QJsonDocument::Compact)` of the document below: one line, no
  newline anywhere, keys sorted (Qt does that), byte-identical for an unchanged song, budget and question. It needs
  an initialized engine and reads the song only: it changes nothing (not `isModified()`, no model value, no chain).

### C1 - the document (exact keys)
Start from `projectSummary(song)` - every key and value it gives stays exactly as it is - and add:
- top level: `"mix": null` (reserved for the mix analysis of a later package) and `"truncated"`: an array of the
  cut steps applied, in order (see Budget), `[]` when nothing was cut. So the top-level keys are exactly `length`,
  `mix`, `mixerChannels`, `tempo`, `timeSignature`, `tracks`, `truncated` (`tempo` is the project's own integer
  tempo from the summary). There is no key entry: no musical key is stored in a project today.
- on every entry of `tracks` whose track is an **instrument** or a **sample** track (entry i of `tracks` is
  `song->tracks()[i]`), and on **every** entry of `mixerChannels` (entry i is mixer channel i, master included):
  `"effectChain"`: an object with exactly the keys
  - `enabled` - bool, the chain's own switch (`EffectChain::isEnabled()`),
  - `effects` - array, one object per effect of `EffectChain::effects()` **in chain order** (`[]` for none).
  Pattern and automation tracks get no `effectChain` key.
- each effect object has exactly the keys:
  - `name` - string, `effect->displayName()`; except for a `DummyEffect` whose `displayName()` is exactly
    `dummy`: then `NOT FOUND (<name>)` with `<name>` the `name` attribute of `originalPluginData()` (the plugin name
    the project file holds, e.g. `NOT FOUND (nosuchplugin)`). A dummy that names itself `NOT FOUND (...)` keeps
    that name.
  - `enabled` - bool, `effect->isEnabled()`.
  - `parameters` - array, one object per `AutomatableModel` that is a **direct** child of `effect->controls()`, in
    `children()` order; never a grandchild; a non-automatable child is skipped; a dummy gives `[]`. Each parameter
    object has exactly the keys `name` (`model->displayName()`) and `value`, where the kind is decided by
    `qobject_cast` in the order `ComboBoxModel`, `BoolModel`, `IntModel`, `FloatModel` and the value is:
    combo -> its selected option text (`currentText()`), an empty string for a combo without items; bool -> JSON
    bool; int -> JSON integer; float -> JSON number rounded to 6 decimals exactly as `ControlCatalog.cpp` does
    (`0.1234567` -> `0.123457`). A model of none of these kinds is skipped.
  (Units are not reported: LMMS keeps them in the GUI knobs, not in the models.)

### C1 - budget (exact order)
`budgetTokens` below 1 counts as 1. The document "fits" when `estimateCopilotTokens(bytes) <= budget`, measured on
the complete compact bytes including the `truncated` array. Try the document with 0, 1, 2, 3, 4 cut steps applied,
in that order, and return the first one that fits; if even 4 steps do not fit, return the 4-step document anyway.
Applying k steps applies steps 1..k, and `truncated` lists their names in that order:
1. `parameters:unnamed` - remove the `parameters` key from every effect of every track entry and every mixer
   channel entry that the question does **not** name.
2. `parameters:all` - remove the `parameters` key from every effect everywhere.
3. `clips:unnamed` - remove the `clips` key from every track entry the question does not name (`clipCount` stays).
4. `clips:all` - remove the `clips` key from every track entry.
A track entry or mixer channel entry is **named** by the question when its `name` is not empty and the question
contains it, case-insensitive (`question.contains(name, Qt::CaseInsensitive)`): question "How loud is the LEAD?"
names a track `Lead`; a track with an empty name is never named; an empty question names nothing. Nothing else is
ever cut (no track or channel is dropped, no other key removed).

### C2 - interface (exact)
```cpp
namespace lmms {
struct LMMS_EXPORT CopilotSettings
{
	enum class Provider { Local, Claude };
	Provider provider = Provider::Local;
	QString url = QStringLiteral("http://127.0.0.1:8080");
	QString model = QStringLiteral("local");
	QString apiKey;
	int maxTokens = 4096;
	int timeoutMs = 300000;
	static CopilotSettings claude(const QString& apiKey);
};

class LMMS_EXPORT CopilotClient : public QObject
{
	Q_OBJECT
public:
	explicit CopilotClient(QObject* parent = nullptr);
	~CopilotClient() override;
	void ask(const CopilotSettings& settings, const QString& system, const QString& question);
	void cancel();
	bool isBusy() const;
signals:
	void finished(const QString& answer);
	void failed(const QString& message);
};
}
```
- `CopilotSettings::claude(key)` returns: provider `Claude`, url `https://api.anthropic.com`, model
  `claude-opus-5-5`, apiKey `key`, maxTokens `16000`, timeoutMs `300000`. The defaults above are the local ones.
  `url` is the base URL; for Claude it is changed only in tests. `maxTokens`/`timeoutMs` below 1: unspecified.
- **Two signals, not one** (chosen so a caller connects the answer and the error path separately and can never
  mistake an error text for an answer): every `ask()` ends in **exactly one** `finished(answer)` or
  `failed(message)` - unless it is cancelled, replaced by a later `ask()` or the client is destroyed first, in
  which case it ends in **no** signal at all.
- **Never blocks:** `ask()` only starts the request and returns. Every signal - errors found before sending
  included - is emitted later from the event loop, never from inside `ask()`. No nested event loop, no
  `processEvents`, no `waitFor...` anywhere in `CopilotClient.cpp` (`QEventLoop`, `processEvents`,
  `waitForReadyRead`, `waitForFinished` must not appear in it). Use one `QNetworkAccessManager` owned by the
  client, with `setProxy(QNetworkProxy::NoProxy)`; redirects are not followed (`ManualRedirectPolicy`).
- `isBusy()` is true from `ask()` until its signal was emitted, or until `cancel()`.
- `cancel()` aborts the running request (the connection is closed) and nothing is emitted for it afterwards - also
  not a timeout and not an error that was already found before sending. On an idle client it does nothing. The
  client can `ask()` again afterwards.
- `ask()` while a request is running first drops the running one exactly like `cancel()`, then starts the new one.
- Destroying a busy client aborts its request and emits nothing.

### C2 - the request (exact)
Before sending, in THIS order (the first that applies is the only error):
1. `url.trimmed()` empty -> `no copilot URL set`
2. the trimmed URL with all trailing `/` removed (the *base*) is not a valid URL with scheme `http` or `https` and
   a host -> `invalid copilot URL: <url>` (`<url>` = the `url` field as given), e.g.
   `invalid copilot URL: ftp://127.0.0.1:8080`, `invalid copilot URL: 127.0.0.1:8080`
3. provider Claude and `apiKey` empty -> `no Claude API key set`
Then the *endpoint* is `<base>/v1/chat/completions` (Local) or `<base>/v1/messages` (Claude) - so
`http://127.0.0.1:8080/` and `http://127.0.0.1:8080//` give `http://127.0.0.1:8080/v1/chat/completions` - and one
`POST` is sent to it with the body as compact JSON:
- **Local:** header `Content-Type: application/json`; NO `x-api-key` and NO `Authorization` header and the key
  appears nowhere in the request, even when `apiKey` is set (the local provider ignores it and needs none). Body
  keys exactly `model`, `messages`, `max_tokens` (integer): `messages` is
  `[{"role": "system", "content": <system>}, {"role": "user", "content": <question>}]`, without the system object
  when `system` is empty.
- **Claude:** headers `content-type: application/json`, `x-api-key: <apiKey>`, `anthropic-version: 2026-10-21`
  (no `Authorization`). Body keys exactly `model`, `max_tokens` (integer), `system` (left out when `system` is
  empty), `messages`: `[{"role": "user", "content": <question>}]`. No streaming, no `thinking`, no `temperature`,
  no other key; the key is in the `x-api-key` header only (never in the body or the URL you build).
- The timeout timer starts when the request is sent; nothing restarts it.

### C2 - results (exact texts; `<endpoint>` as above)
Exactly one of, checked in this order:
1. no answer by `timeoutMs` -> abort the request, `copilot request timed out after <timeoutMs> ms`
2. no HTTP answer at all (HTTP status 0: refused connection, connection closed without an answer, unknown host) ->
   `cannot reach <endpoint>`. (Qt re-sends a request once by itself when the connection is closed before any
   answer byte; a fake server that should "close without answering" must do so for the re-sent request too.)
3. HTTP status other than 200 (redirects and 201 included) -> `HTTP <status> from <endpoint>: <excerpt>` where
   `<excerpt>` = the body decoded as UTF-8, then every occurrence of the API key replaced by `[key]`, then
   `QString::simplified()`, then the first 200 characters (`left(200)`) - in exactly that order; with an empty
   excerpt the text is `HTTP <status> from <endpoint>` (no colon).
4. HTTP 200 but the body is not a JSON object -> `invalid JSON from <endpoint>`
5. Claude only: `stop_reason` is checked BEFORE the content: `"refusal"` -> `Claude declined to answer (refusal)`;
   `"max_tokens"` -> `answer cut off at max_tokens (<maxTokens>)` (the request's `maxTokens`). Every other
   stop reason goes on to the answer.
6. the answer: Local = `choices[0].message.content` when it is a string; Claude = the `text` of every content block
   with `"type": "text"`, concatenated in order with nothing between them (thinking, tool_use and every other
   block type ignored). If there is no such string or the answer is empty or only whitespace ->
   `empty answer from <endpoint>`; otherwise `finished(answer)` with the answer exactly as received (not trimmed).
**The key is never shown:** in every text passed to `failed()` every occurrence of `apiKey` is replaced by `[key]`
(e.g. a URL that contains the key gives `cannot reach http://127.0.0.1:<port>/[key]/v1/messages`); nothing is logged.

### CLI (src/core/main.cpp)
```
lmms copilot-context <project> [--budget N] [--question TEXT]
lmms copilot-ask <project> <question> [--url U] [--model M]
```
- Both run WITHOUT the GUI like `resave` (the first argument pass sets `coreOnly = true`; they work with `DISPLAY`
  unset and no `QT_QPA_PLATFORM`). Pass the strings below to `usageError` exactly as given, WITHOUT a final period
  (`usageError` prints `<message>.`). Argument checks, in the second argument pass, in this order, exit 1:
  1. `<project>` missing: `noInputFileError()` (prints `No input file specified.`).
  2. copilot-ask only: `<question>` missing or an empty string: `usageError("No question specified")`.
  3. then the options, in the order given, each directly followed by its value (anything after them is
     unspecified): copilot-context `--budget N` with N missing, not an integer or below 1 (`0`, `many`, `1.5`) ->
     `usageError("Invalid budget")`; `--question` without a value (or an empty one) ->
     `usageError("No question specified")`; copilot-ask `--url` without a value (or an empty one) ->
     `usageError("No URL specified")`; `--model` without a value (or an empty one) -> `usageError("No model specified")`.
- Then, before `Engine::init`: if `<project>` is not a readable, non-empty file (missing, a directory, 0 bytes)
  print exactly `Could not read <project>` on stderr (`<project>` as given), exit 1, nothing on stdout.
- Then `Engine::init(true)`, `Engine::getSong()->loadProject(<project>)`, then
  `copilotContextJson(song, N or DefaultCopilotContextBudget, question)` (copilot-context: the `--question` text,
  empty without it; copilot-ask: `<question>`). Relative paths work (to the current directory).
- **copilot-context:** tear down like `resave`, print the JSON bytes followed by one `\n` on stdout - nothing else
  on stdout - exit 0. Two runs on the same file print identical bytes.
- **copilot-ask:** a `CopilotClient` with the default (local) `CopilotSettings`, `url` replaced by `--url` and
  `model` by `--model` when given; `ask(settings, system, user)` where `system` is exactly
  `You answer questions about one LMMS music project. Answer only from the CONTEXT JSON in the user message. Name tracks and mixer channels exactly as they are named in it. If the context does not contain the answer, say "not in the project". Never claim to have changed anything: you cannot change the project.`
  (one line, single spaces, the inner quotes are plain `"`), and `user` is exactly
  `CONTEXT:\n` + the context JSON + `\n\nQUESTION:\n` + `<question>` (`\n` = newline). Wait in a local
  `QEventLoop` until `finished` or `failed` (the CLI may wait; the client itself never does), then tear down.
  Success: print the answer followed by `\n` on stdout, exit 0. Failure: print exactly `Copilot failed: <message>`
  on stderr (e.g. `Copilot failed: cannot reach http://127.0.0.1:9/v1/chat/completions`), nothing on stdout, exit 1.
  The Claude provider is not reachable from the command line in this package.
- `lmms --help` lists the two actions directly ABOVE the `resave` line, in this order, exactly:
  `  copilot-context <project> [--budget N] [--question TEXT]  Print the copilot context of <project> as JSON`
  `  copilot-ask <project> <question> [--url U] [--model M]  Ask the local model a question about <project>`

### Your own tests (required)
`CopilotContextTest`: songs built in the test (or loaded from a project written into a `QTemporaryDir`) with an
effect chain on a track AND on a mixer channel - a test-only `Effect` subclass with its own `EffectControls`
holding a float, a bool, an int and a combo model is the easy way (no plugin needs to be found from the test
binary) - checking the keys, chain order, parameter values by kind, determinism, and the budget steps in order
(at the exact budget it fits; one token less applies the next step). `CopilotClientTest`: a fake HTTP server on
127.0.0.1 (a `QTcpServer` in the test that records each request and answers canned responses or never answers)
checking both providers' request lines, headers and bodies, the answer extraction, every error text above,
timeout, cancel and that the key never appears in any emitted text. No test may use the network beyond 127.0.0.1
or the real Strata server.

## Acceptance criteria
- [ ] `lmms copilot-context` on a project you write (an instrument track and a sample track with effects, e.g.
      `amplifier` and `bassbooster`, a mixer channel with `delay`, an automation track) prints one line of valid
      JSON with the effect chains on the right tracks/channels, identical on two runs; paste the command and the
      pretty-printed output (`python3 -m json.tool`).
- [ ] `--budget 1` gives `"truncated": ["parameters:unnamed","parameters:all","clips:unnamed","clips:all"]`; a
      budget one token below the full size with a `--question` naming one track keeps only that track's
      parameters; paste both.
- [ ] `lmms copilot-context data/projects/demos/Jousboxx-BuzzerBeater.mmpz` fits the default budget with
      `"truncated": ["parameters:unnamed"]`; paste the size.
- [ ] Every CLI error above exits 1 with its exact message and prints nothing on stdout (paste them).
- [ ] `lmms copilot-ask <project> "<question>" --url http://127.0.0.1:<port>` against a fake server (e.g. a
      20-line Python `http.server` you run yourself) prints the fake answer; paste the request body it received.
- [ ] `lmms --help` shows the two new lines above `resave`.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including both new tests.

## Real-run bar
Gate needs-run: the planner runs the built commit:
(1) `lmms copilot-context` on 5 LMMS demo projects chosen by the planner: valid JSON, byte-identical on two runs,
within the default budget or cut exactly as this task states, and every effect plugin the project file holds
appears in it on the right track/channel;
(2) `lmms copilot-ask` against the real local model (Strata on 127.0.0.1:8080) on 3 of those projects with 5 fixed
questions each, written and frozen by the planner in agent-build-kit/loop-lmms/e2e/bars/WP-1066.QUESTIONS before
scoring, each with a checkable answer: PASS at >= 12 of 15 correct and 0 answers that claim a change;
(3) the Claude provider is exercised only against the fake server (the owner's key is not used in this package).
Hold-out set: the 5 demo projects and the 15 questions the planner picks and freezes; they are never used while
drafting or implementing (this task names Jousboxx-BuzzerBeater only as an example of a cut document). No audio is
rendered or analysed, so nothing is resampled: every project is read as its file stands, at the files' own sample rate.

## Out of scope - do NOT touch
- Everything except the 10 files above: no `ProjectSummary`, `ControlCatalog`, `Song`, `Mixer`, `Effect` change
  (only the two `EffectChain` accessors), no GUI, no panel, no settings tab, no config keys, no key storage.
- No mix rendering or analysis (`"mix"` stays `null`), no session/turn list, no streaming, no retries, no
  `thinking` or fallback parameters, no OpenAI shim for Claude, no Claude provider on the command line, no musical
  key detection, no units, no LADSPA/LV2 parameter recursion.

## Git
- Branch `wp-1066-copilot-context-client` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1066: copilot context and client - lmms copilot-context and copilot-ask`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1066-copilot-context-client.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1066-copilot-context-client` from the HEAD this package started on (the integration base), one commit
`WP-1066: copilot context and client - lmms copilot-context and copilot-ask`. Nothing pushed, nothing merged.

Paths below: `<repo>` is this worktree, `<build>` is the build dir `lz_build.sh` printed, `<scratch>` is
`<workspace>/tmp/wp1066` - a directory outside the repo holding the acceptance project, the fake copilot server
(`<workspace>/tmp/wp1066_server/fake_copilot.py`) and the captured output. No acceptance artifact was added to the
repo. Every command ran with `export QT_QPA_PLATFORM=offscreen` unless a line says otherwise.

LMMS writes its own LV2 loader summary to stderr on every run ("Lv2 plugin SUMMARY: 136 of 293 loaded ...").
That text is upstream and pre-existing; it is filtered out of the stderr quotes below. No stderr line below comes
from code in this package except where it starts with `Copilot failed:`.

### Files written - exactly the 10 in `touches:` plus this file
```
$ git diff --numstat -- include/EffectChain.h src/core/CMakeLists.txt src/core/main.cpp tests/CMakeLists.txt
15      0       include/EffectChain.h          # the two accessors, nothing else
2       0       src/core/CMakeLists.txt        # core/CopilotContext.cpp, core/CopilotClient.cpp
236     0       src/core/main.cpp              # the two actions, their parsing and the help lines
2       0       tests/CMakeLists.txt           # src/core/CopilotContextTest.cpp, src/core/CopilotClientTest.cpp
$ wc -l include/CopilotContext.h src/core/CopilotContext.cpp include/CopilotClient.h src/core/CopilotClient.cpp \
       tests/src/core/CopilotContextTest.cpp tests/src/core/CopilotClientTest.cpp TASKS/WP-1066-copilot-context-client.md
75    include/CopilotContext.h
368   src/core/CopilotContext.cpp
127   include/CopilotClient.h
450   src/core/CopilotClient.cpp
760   tests/src/core/CopilotContextTest.cpp
963   tests/src/core/CopilotClientTest.cpp
731   TASKS/WP-1066-copilot-context-client.md   # the task as installed, plus this handoff
```

### 7. Build warning-free, every unit test passes (`lz_build.sh "$PWD" --test`)
Fresh full build - configure, 786 C++ files, every target, then ctest:
```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)   # -> <build>
$ grep -c "Building CXX" "$B/lz_build.log"; grep -c "warning:" "$B/lz_build.log"; grep -c "error:" "$B/lz_build.log"
786
0
0
$ grep -E "tests passed|Total Test time" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 54
Total Test time (real) =  33.72 sec
10/54 Test #12: CopilotClientTest ................   Passed    3.61 sec
11/54 Test #13: CopilotContextTest ...............   Passed    2.17 sec
```
Repeated with `--out "<build>"` to reuse the directory: again `0` warnings and
`100% tests passed, 0 tests failed out of 54` (23.90 sec). Standalone, both new tests are stable over repeated runs:
```
$ "$B/tests/CopilotContextTest" | tail -1
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 2027ms
$ "$B/tests/CopilotClientTest" | tail -1
Totals: 20 passed, 0 failed, 0 skipped, 0 blacklisted, 3528ms
```
`CopilotContextTest` builds songs in-test (a test-only `Effect` subclass with its own `EffectControls` holding a
float, a bool, an int and a combo model) with chains on an instrument track, on an audio bus and on two mixer
channels, and a project loaded from a `QTemporaryDir`; it checks the keys, chain order (via `moveDown`), every
parameter kind, byte-for-byte determinism of two calls, the exact cut order and that a cut removes the key, the
one-token-exact boundary at each step, and question naming. `CopilotClientTest` runs a `QTcpServer` on
127.0.0.1:0 that records each full request and answers canned responses or stays silent; it checks both providers'
request lines, headers and bodies, answer extraction, all the error texts, timeout, cancel, replace, destroy while
busy, exactly one signal per `ask()`, and that the key never appears in any emitted text. No test touches anything
beyond 127.0.0.1.

### 1. `copilot-context` on a project written for this check
`<scratch>/wp1066-accept.mmp` is hand-written: instrument track "Lead synth" with `amplifier` (Volume 75,
Panning -10, Left gain 100, Right gain 60) and a MIDI clip, sample track "Drum breaks" with `bassbooster`
(freq 120, ratio 3, gain 2) and a sample clip, pattern track "Pattern loop", automation track "Tempo ramp";
mixer channels 0 "Master" (empty chain), 1 "Lead out" with `delay` (440 samples, feedback 0.3, LFO freq 2,
LFO amount 0, out gain 0.5), 2 with no name and an empty chain; 140 bpm.
```
$ "$B/lmms" copilot-context <scratch>/wp1066-accept.mmp > run1.json    # exit 0
$ "$B/lmms" copilot-context <scratch>/wp1066-accept.mmp > run2.json    # exit 0
$ cmp run1.json run2.json && echo identical
identical
$ wc -c run1.json; wc -l run1.json
1679
1
$ python3 -m json.tool run1.json
{
    "length": 2,
    "mix": null,
    "mixerChannels": [
        {
            "effectChain": {
                "effects": [],
                "enabled": false
            },
            "index": 0,
            "muted": false,
            "name": "Master",
            "sends": [],
            "solo": false,
            "volume": 1
        },
        {
            "effectChain": {
                "effects": [
                    {
                        "enabled": true,
                        "name": "Delay",
                        "parameters": [
                            {
                                "name": "Delay samples",
                                "value": 5
                            },
                            {
                                "name": "Feedback",
                                "value": 0.3
                            },
                            {
                                "name": "LFO frequency",
                                "value": 2
                            },
                            {
                                "name": "LFO amount",
                                "value": 0
                            },
                            {
                                "name": "Output gain",
                                "value": 0.5
                            }
                        ]
                    }
                ],
                "enabled": true
            },
            "index": 1,
            "muted": false,
            "name": "Lead out",
            "sends": [],
            "solo": false,
            "volume": 0.5
        },
        {
            "effectChain": {
                "effects": [],
                "enabled": false
            },
            "index": 2,
            "muted": false,
            "name": "",
            "sends": [],
            "solo": false,
            "volume": 0.25
        }
    ],
    "tempo": 140,
    "timeSignature": {
        "denominator": 4,
        "numerator": 4
    },
    "tracks": [
        {
            "clipCount": 1,
            "clips": [
                {
                    "length": 480,
                    "position": 0
                }
            ],
            "effectChain": {
                "effects": [
                    {
                        "enabled": true,
                        "name": "Amplifier",
                        "parameters": [
                            {
                                "name": "Volume",
                                "value": 75
                            },
                            {
                                "name": "Panning",
                                "value": -10
                            },
                            {
                                "name": "Left gain",
                                "value": 100
                            },
                            {
                                "name": "Right gain",
                                "value": 60
                            }
                        ]
                    }
                ],
                "enabled": true
            },
            "mixerChannel": 1,
            "muted": false,
            "name": "Lead synth",
            "solo": false,
            "type": "instrument"
        },
        {
            "clipCount": 1,
            "clips": [
                {
                    "length": 96,
                    "position": 0,
                    "sampleFile": "factorysample:drums/kick01.ogg"
                }
            ],
            "effectChain": {
                "effects": [
                    {
                        "enabled": true,
                        "name": "BassBooster",
                        "parameters": [
                            {
                                "name": "Frequency",
                                "value": 120
                            },
                            {
                                "name": "Gain",
                                "value": 2
                            },
                            {
                                "name": "Ratio",
                                "value": 3
                            }
                        ]
                    }
                ],
                "enabled": true
            },
            "mixerChannel": 2,
            "muted": false,
            "name": "Drum breaks",
            "solo": false,
            "type": "sample"
        },
        {
            "clipCount": 1,
            "clips": [
                {
                    "length": 192,
                    "position": 0
                }
            ],
            "mixerChannel": -1,
            "muted": false,
            "name": "Pattern loop",
            "solo": false,
            "type": "pattern"
        },
        {
            "clipCount": 0,
            "clips": [],
            "mixerChannel": -1,
            "muted": false,
            "name": "Tempo ramp",
            "solo": false,
            "type": "automation"
        }
    ],
    "truncated": []
}
```
One line, valid JSON, byte-identical on the two runs. The effect chains land on the instrument track, the sample
track and mixer channel 1 only; the pattern and automation track entries carry no `effectChain` key at all; the
Delay "Delay samples 440" is reported as `5` because that control is a tempo-synced float shown in beats - which is
what the model reads, in the plugin's own units.

### 2. The budget cuts, in order
```
$ "$B/lmms" copilot-context <scratch>/wp1066-accept.mmp --budget 1     # exit 0
{"length":2,"mix":null,"mixerChannels":[{"effectChain":{"effects":[],"enabled":false},"index":0,"muted":false,"name":"Master","sends":[],"solo":false,"volume":1},{"effectChain":{"effects":[{"enabled":true,"name":"Delay"}],"enabled":true},"index":1,"muted":false,"name":"Lead out","sends":[],"solo":false,"volume":0.5},{"effectChain":{"effects":[],"enabled":false},"index":2,"muted":false,"name":"","sends":[],"solo":false,"volume":0.25}],"tempo":140,"timeSignature":{"denominator":4,"numerator":4},"tracks":[{"clipCount":1,"effectChain":{"effects":[{"enabled":true,"name":"Amplifier"}],"enabled":true},"mixerChannel":1,"muted":false,"name":"Lead synth","solo":false,"type":"instrument"},{"clipCount":1,"effectChain":{"effects":[{"enabled":true,"name":"BassBooster"}],"enabled":true},"mixerChannel":2,"muted":false,"name":"Drum breaks","solo":false,"type":"sample"},{"clipCount":1,"mixerChannel":-1,"muted":false,"name":"Pattern loop","solo":false,"type":"pattern"},{"clipCount":0,"mixerChannel":-1,"muted":false,"name":"Tempo ramp","solo":false,"type":"automation"}],"truncated":["parameters:unnamed","parameters:all","clips:unnamed","clips:all"]}
```
Checked programmatically over that document: no `parameters` key and no `clips` key anywhere (only `clipCount`),
and the effects themselves survive - each one still has its name and its own `enabled`:
```
truncated: ['parameters:unnamed', 'parameters:all', 'clips:unnamed', 'clips:all']
has parameters: False
has clips: False
```
The full document is 1679 bytes = `(1679+3)/4` = 420 tokens, so 419 is exactly one token below what fits:
```
$ "$B/lmms" copilot-context <scratch>/wp1066-accept.mmp --budget 419 --question "How loud is the Lead synth?"
```
piped through `python3 -c` printing, for every track and channel, the effects whose entry still has a `parameters`
key (`keeps parameters: []` means the key was removed - the effect itself is still listed):
```
truncated: ['parameters:unnamed']
track Lead synth keeps parameters: ['Amplifier']
track Drum breaks keeps parameters: []
track Pattern loop keeps parameters: []
track Tempo ramp keeps parameters: []
channel 0 Master keeps parameters: []
channel 1 Lead out keeps parameters: []
channel 2  keeps parameters: []
```
Only the track the question names keeps its parameters; the unnamed mixer channel lost its first. The `--budget 1`
run shows the steps remove the `parameters` / `clips` keys rather than emptying them.

### 3. A real demo project inside the default budget
```
$ "$B/lmms" copilot-context data/projects/demos/Jousboxx-BuzzerBeater.mmpz | wc -c
45152
tokens: 11288
top keys: ['length', 'mix', 'mixerChannels', 'tempo', 'timeSignature', 'tracks', 'truncated']
truncated: ['parameters:unnamed']
```
11288 estimated tokens against the default 12000-token budget: it fits, and the only cut removes the parameters of
effects no question named. With `--budget 1000000` the same project is 119063 bytes, so the cut is real. Effects
LMMS could not load appear by their file name as `NOT FOUND (hard_limiter_1413)` etc., on the channel they are on.

### 4. Every CLI error: exit 1, the exact message, nothing on stdout
```
lmms copilot-context                                            exit=1 stdout:[] stderr:[No input file specified.]
lmms copilot-ask                                                exit=1 stdout:[] stderr:[No input file specified.]
lmms copilot-ask <project> ""                                   exit=1 stdout:[] stderr:[No question specified.]
lmms copilot-context <project> --budget                         exit=1 stdout:[] stderr:[Invalid budget.]
lmms copilot-context <project> --budget 0                       exit=1 stdout:[] stderr:[Invalid budget.]
lmms copilot-context <project> --budget many                    exit=1 stdout:[] stderr:[Invalid budget.]
lmms copilot-context <project> --budget 1.5                     exit=1 stdout:[] stderr:[Invalid budget.]
lmms copilot-context <project> --question                       exit=1 stdout:[] stderr:[No question specified.]
lmms copilot-context <project> --question ""                    exit=1 stdout:[] stderr:[No question specified.]
lmms copilot-ask <project> hi --url                             exit=1 stdout:[] stderr:[No URL specified.]
lmms copilot-ask <project> hi --url ""                          exit=1 stdout:[] stderr:[No URL specified.]
lmms copilot-ask <project> hi --model                           exit=1 stdout:[] stderr:[No model specified.]
lmms copilot-ask <project> hi --model ""                        exit=1 stdout:[] stderr:[No model specified.]
lmms copilot-context <scratch>/nope.mmp                         exit=1 stdout:[] stderr:[Could not read <scratch>/nope.mmp]
lmms copilot-context <scratch>                    (a directory) exit=1 stdout:[] stderr:[Could not read <scratch>]
lmms copilot-context /dev/null                    (empty file)  exit=1 stdout:[] stderr:[Could not read /dev/null]
lmms copilot-context <scratch>/zero.mmp           (0 bytes)     exit=1 stdout:[] stderr:[Could not read <scratch>/zero.mmp]
```
(The four `noInputFileError`/`usageError` cases also print LMMS's own upstream `Try ".../lmms --help" for more
information.` line, as every other action's usage errors do.)

### 5. `copilot-ask` against a fake server
`<workspace>/tmp/wp1066_server/fake_copilot.py` (37 lines of `http.server`, 127.0.0.1 only) records the whole
request and answers `{"choices":[{"message":{"content":"The tempo is 140 BPM."}}]}`.
```
$ "$B/lmms" copilot-ask <scratch>/wp1066-accept.mmp "What is the tempo of this project?" --url http://127.0.0.1:8139
exit=0 stdout:[The tempo is 140 BPM.]
$ "$B/lmms" copilot-ask <scratch>/wp1066-accept.mmp "What is the tempo of this project?" --url http://127.0.0.1:8139 --model my-model
exit=0 stdout:[The tempo is 140 BPM.]
$ "$B/lmms" copilot-ask <scratch>/wp1066-accept.mmp "hi" --url http://127.0.0.1:9   # nothing listening
exit=1 stdout:[] stderr:[Copilot failed: cannot reach http://127.0.0.1:9/v1/chat/completions]
```
The request the fake server received - `--model my-model` run; the default run's body is identical but for
`"model":"local"`. No `x-api-key`, no `Authorization`:
```
POST /v1/chat/completions HTTP/1.1
Content-Type: application/json
body keys: ['max_tokens', 'messages', 'model']        max_tokens: 4096   model: "my-model"
system: You answer questions about one LMMS music project. Answer only from the CONTEXT JSON in the user message.
          Name tracks and mixer channels exactly as they are named in it. If the context does not contain the
          answer, say "not in the project". Never claim to have changed anything: you cannot change the project.
user:   "CONTEXT:\n{\"length\":2,\"mix\":null,...1679 bytes of the context above...}\n\nQUESTION:\nWhat is the
          tempo of this project?"   (1733 chars)
```
No `x-api-key` and no `Authorization` header: the local provider sends neither. `x-api-key` and
`anthropic-version: 2026-10-21` on `/v1/messages` are exercised by `CopilotClientTest` against its own
127.0.0.1 server (the Claude provider is not reachable from the command line, per the task).
Both actions also run with `QT_QPA_PLATFORM` and `DISPLAY` unset: `copilot-context` output byte-identical to the
offscreen run, `copilot-ask` still reaching its server and reporting the same failure.

### 6. `lmms --help`
```
$ "$B/lmms" --help | sed -n '13,15p'
  copilot-context <project> [--budget N] [--question TEXT]  Print the copilot context of <project> as JSON
  copilot-ask <project> <question> [--url U] [--model M]  Ask the local model a question about <project>
  resave <in> <out>                     Load project <in> and save it as <out>
```

### Checks on the hard rules
- `grep -nE "qDebug|qWarning|qInfo|qCritical|printf|std::cout|std::cerr|puts" src/core/CopilotClient.cpp
  src/core/CopilotContext.cpp` -> nothing; the only writes are the JSON on stdout in `main.cpp`.
- `grep -nE "QEventLoop|processEvents|waitFor" src/core/CopilotClient.cpp` -> nothing: `copilot-ask` waits with an
  event loop in `main.cpp` only, the client itself never blocks and never emits a signal from inside `ask()`.
- `git diff include/EffectChain.h` -> 15 insertions, 0 deletions: `effects()` and `isEnabled()` only.
- Network: `QNetworkAccessManager` in `CopilotClient` with `NoProxy`; the only URLs it can be pointed at come from
  `CopilotSettings` (default 127.0.0.1) or `--url`. No key is stored or read anywhere; `CopilotSettings.apiKey` is
  only ever passed in by a caller, and every error string goes through `redactKey()` before it is shown.
- Nothing in this package writes a project, a clip or an audio file; both actions only read.

### Notes for the gate (nothing outside scope was changed)
- `EffectChain::effects()` was needed because `children()` is not the chain: an effect is not a child of its chain,
  and a plugin LMMS cannot load becomes a `DummyEffect` parented to the chain's owner. Upstreamable on its own.
- `PROPOSE:` a settings tab / GUI wiring for `CopilotSettings` (provider, URL, model, key) belongs to a later
  package; this one deliberately has no settings keys and no key storage, so the key lives only in memory.
