---
id: WP-1075
title: "Copilot v0 C4 part 1 - CopilotTurn and a multi-turn ask() on CopilotClient (the one-question ask() becomes exactly a conversation of one user turn)"
phase: C
status: ready
depends_on: [WP-1066]
estimate_agent_hours: 1
human_review: none
touches: [include/CopilotClient.h, src/core/CopilotClient.cpp, tests/src/core/CopilotClientTest.cpp]
---

## Context - why this exists
Copilot v0 (`<workspace>/lmms-spike/COPILOT-v0-DESIGN.md`, package C4) answers follow-up questions: "which track
is the lead?" → "Lead Synth" → "and its mixer channel?" only works if the earlier question-answer pairs go back to
the model with the new question. WP-1066's `CopilotClient` can send one question, so a follow-up has to re-ask
everything. This package adds **the turn list to the client** and nothing else: no session object, no panel, no CLI
change, no storage of turns (C5 and the CLI session come later).

Reuse, do not reimplement (read `include/CopilotClient.h` and `src/core/CopilotClient.cpp` first):
- `endpointOf(settings, &endpoint, &message)` - WP-1066's three pre-send checks (`no copilot URL set`,
  `invalid copilot URL: <url>`, `no Claude API key set`) in that order. Your new checks run AFTER these three.
- `requestBody(settings, system, ...)` - the body builder; it already knows both providers.
- `redactKey`, `settle`, the `m_generation` request id, `cancel()`, the `QTimer::singleShot(0, ...)` that defers a
  pre-send error. Every one of those rules from WP-1066 stays exactly as it is.
- `tests/src/core/CopilotClientTest.cpp`'s `FakeCopilotServer` (records each request, answers canned responses) -
  your new slots use it as it stands.

Verified on this base (measured, do not re-derive):
- `QJsonDocument::toJson(QJsonDocument::Compact)` writes one line, keys sorted by name, and **no trailing newline**.
  So the body `ask(settings, "SYS", "QUES")` sends with the default local settings is exactly
  `{"max_tokens":4096,"messages":[{"content":"SYS","role":"system"},{"content":"QUES","role":"user"}],"model":"local"}`
  and with `CopilotSettings::claude("k-key")` (url pointed at the test server) exactly
  `{"max_tokens":16000,"messages":[{"content":"QUES","role":"user"}],"model":"claude-opus-5-5","system":"SYS"}` -
  both captured from the base tree, byte for byte. Keeping those two byte sequences unchanged for the existing
  `ask()` is part of this package.
- The real local model (Strata, `http://127.0.0.1:8080`, model name `local`) accepts a `messages` array holding
  `system`, `user` and `assistant` objects and answers the last one: a 3-turn conversation (context turn, an
  assistant turn, the question) answered `3` for "which mixer channel is the lead on" - i.e. it used the earlier
  turns. (Measured with the reference on this base against the model actually loaded here,
  `qwen3.8-flash-next-iq3_s`: one request, HTTP 200, answer `3` in 5.3 s - the helper is
  `<stem>.handover/real_turn_probe.cpp`.)
- The client never blocks and never logs; `ask()` while busy drops the running request exactly like `cancel()`.

## Spec - normative (this task file is the contract)

### Files (these 3, plus the task file; stage no others)
- `include/CopilotClient.h` - the `CopilotTurn` struct, the second `ask()` declaration, `#include <vector>`. Its
  `#ifndef LMMS_COPILOT_CLIENT_H` include guard and everything else in it stay as they are.
- `src/core/CopilotClient.cpp` - the two `ask()` definitions and the body builder. Still no `qDebug`, `qWarning`,
  `qInfo`, `qCritical`, `printf`/`fprintf`, `std::cout`/`std::cerr` or `puts` in it, and no `QEventLoop`,
  `processEvents`, `waitForReadyRead` or `waitForFinished` (WP-1066 rules, still checked).
- `tests/src/core/CopilotClientTest.cpp` - four new slots, at the end of the existing ones; **no existing line of
  this file is changed or removed**, so every existing `CopilotClientTest` slot passes unchanged.
- No new file, no `CMakeLists.txt` line, no other file.

### Interface (exact)
```cpp
namespace lmms {

struct LMMS_EXPORT CopilotTurn
{
	QString role;
	QString content;
};

class LMMS_EXPORT CopilotClient : public QObject
{
	// ... unchanged ...
	void ask(const CopilotSettings& settings, const QString& system,
		const QString& question);
	void ask(const CopilotSettings& settings, const QString& system,
		const std::vector<CopilotTurn>& turns);
};
}
```
- `CopilotTurn` is a plain aggregate: exactly the two `QString` members above, in this order, no constructor and no
  other member. A default-constructed turn has an empty `role` and an empty `content`.
- `ask(settings, system, question)` is **exactly** `ask(settings, system, <a list of one turn whose role is
  `user` and whose content is `question`>)`: same endpoint, same headers, byte-identical body, same behaviour for
  every WP-1066 rule. In particular an empty `question` is still a question and is still sent (see rule 4).
- The new overload follows every WP-1066 rule of `ask()`: never blocks (a pre-send refusal is emitted later from
  the event loop, never from inside `ask()`), exactly one `finished` or `failed` signal unless it was cancelled,
  replaced by a later `ask()` or the client destroyed first, `isBusy()` true from `ask()` until that signal,
  `cancel()` drops it silently, and the API key is never shown in any text.

### The request body of a conversation (exact)
`turns` are sent in the order they are in the list, one JSON object per turn with exactly the keys `role` and
`content`, taken **exactly as given** - no trimming, no case change, an empty `content` is sent as `""`. No turn is
dropped, added, reordered or merged, and nothing is added between turns.
- **Local provider** (`/v1/chat/completions`): `messages` = the system object
  `{"role": "system", "content": <system>}` when `system` is not empty, then the turn objects in order. Body keys
  exactly `model`, `messages`, `max_tokens` (integer). So for `system` `SYS` and the three turns
  `user`/`a`, `assistant`/`b`, `user`/`c` with the default settings the body is
  `{"max_tokens":4096,"messages":[{"content":"SYS","role":"system"},{"content":"a","role":"user"},{"content":"b","role":"assistant"},{"content":"c","role":"user"}],"model":"local"}`
- **Claude provider** (`/v1/messages`): `messages` = the turn objects in order - **never** a system object inside
  `messages`; `system` stays the top-level key, present only when `system` is not empty. Body keys exactly `model`,
  `max_tokens` (integer), `system` (only when non-empty), `messages`. Headers and the key rule are WP-1066's:
  `x-api-key` and `anthropic-version: 2026-10-21`, the key never in the body or the URL.
- The answer of the last turn is read exactly as WP-1066 reads it (local `choices[0].message.content`, Claude the
  `text` blocks, `stop_reason` before the content).

### Refused before sending (exact order, exact texts)
A conversation that cannot be asked is reported **after** WP-1066's three checks, which keep their order and their
texts (`no copilot URL set`, then `invalid copilot URL: <url>`, then `no Claude API key set`), and then, the first
that applies being the only error:
4. `turns` is empty -> `no question`
5. a turn whose `role` is neither `user` nor `assistant` -> `invalid turn role: <role>`. The roles are compared
   exactly (`"User"`, `"user "`, `""`, `"system"` and `"tool"` are all invalid; `"user"` and `"assistant"` are the
   only valid ones), the list is scanned in order and the FIRST invalid turn names `<role>`, written out as it was
   given - an empty role therefore gives exactly `invalid turn role: ` with a trailing space.
6. the first turn or the last turn is not a `user` turn -> `turns must start and end with a user turn`
- Rules 5 and 6 are checked over the whole list before anything is sent, so a bad role in the middle or at the end
  of an otherwise good conversation is still the error reported; and rule 5 is decided **before** rule 6, e.g. a
  single turn whose role is `tool` gives `invalid turn role: tool`, not the start/end text.
- A one-turn list whose role is `user` is valid (the smallest conversation); a one-turn list whose role is
  `assistant` is refused by rule 6. Two `user` turns in a row (no `assistant` between them) are allowed - there is
  no alternation rule and no limit on the number of turns.
- A refusal sends nothing at all (the server records no request), and is emitted like WP-1066's pre-send errors:
  never from inside `ask()`, exactly one `failed(text)`, `isBusy()` true until then, and `cancel()` before the event
  loop gets it means no signal at all. The text goes through the same API-key redaction as every other failure:
  Claude settings with key `K` and a turn whose role is `K` fail as `invalid turn role: [key]`.
- The client can be asked again after a refusal, with either overload, and behaves normally.

### Your own tests (required)
Four new slots in `tests/src/core/CopilotClientTest.cpp`, using the existing `FakeCopilotServer`:
`testMultiTurnLocalBody` (a 3-turn list, the local body), `testMultiTurnClaudeBody` (the same list, the Claude body
and its headers), `testSingleTurnMatchesQuestion` (the question overload and a one-turn list give the same request
bytes, and an empty question is still sent), `testTurnRefusals` (each refusal text above, nothing sent, the error
arrives from the event loop).

## Acceptance criteria
- [x] Build warning-free and every unit test passes (`bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD"
      --test`), including the unchanged `CopilotClientTest` slots and your four new ones.
- [x] In your handoff, paste `git diff --stat` (exactly the 3 files) and the output of the four new slots
      (`$B/tests/CopilotClientTest`): the 3-turn bodies as the fake server received them and each refusal text.
- [x] Paste the body bytes your `testSingleTurnMatchesQuestion` compares, for the question overload and for the
      one-turn list, and show they are equal.
- [x] Show `git diff` of `tests/src/core/CopilotClientTest.cpp` adds lines only (no `-` line).
- [x] One real 3-turn conversation against the local model on `127.0.0.1:8080` (a test-only slot you run yourself
      and delete, or a short note that you drove the built client) - paste the answer; it must use the earlier turn.

## Real-run bar
Gate needs-run: the planner runs the built commit. Pipeline: a 3-turn conversation (context turn, assistant turn,
question) through `ask(settings, system, turns)` against the real local model on `127.0.0.1:8080`, on 3 projects
the planner picks from `data/projects/demos` and freezes, 2 follow-up questions each. Hold-out set: those 3 projects
and those 6 questions, never used while drafting or implementing. Pass bar: 6 of 6 follow-up answers correct
(the answer names what only the earlier turn states), 0 answers that claim a change, and `lmms copilot-ask` (the
one-question path) unchanged on the same projects. No audio is rendered or analysed, so nothing is resampled: every
project is read as its file stands, at the files' own sample rate.

## Out of scope - do NOT touch
- Everything except the 3 files above: no change to `CopilotSettings`, `CopilotContext`, `main.cpp`, any GUI file,
  any CMakeLists, `ProjectSummary` or the sidecar client.
- No session or turn storage, no transcript, no trimming/normalising of roles or contents, no lower-casing, no
  alternation requirement, no maximum number of turns, no token budget for the conversation, no streaming, no
  retries, no `--then` on the command line, no Claude key storage.
- No new provider, no new endpoint, no change to the answer reading or to any WP-1066 error text.

## Git
- Branch `wp-1075-copilotclient-multi-turn-ask` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1075: copilot multi-turn ask - CopilotTurn and ask() with a turn list`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1075-copilotclient-multi-turn-ask.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was built
`include/CopilotClient.h`: the `CopilotTurn` aggregate (`role`, `content`, nothing else), the second `ask()`
declaration, `#include <vector>`; the include guard and everything else untouched.
`src/core/CopilotClient.cpp`: `requestBody()` now takes the turn list, `turnsOk()` adds the three conversation
checks after `endpointOf()`'s three, and `ask(settings, system, question)` is now exactly
`ask(settings, system, {{"user", question}})`. No other file, no CMakeLists line.

### Acceptance criteria

**1. Build warning-free, every unit test passes.**

```
$ LZ_JOBS=6 bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out <build-dir>
<build-dir>
EXIT=0
```
and from that build's log (`lz_build.log`, ctest part):
```
 1/55 Test #12: CopilotClientTest ................   Passed    7.21 sec
...
100% tests passed, 0 tests failed out of 55
Total Test time (real) =  31.22 sec
```

Warning-free: the build log has no line containing "warning" or "error" at all.

```
$ grep -icE "warning|error" <build-dir>/lz_build.log
0
```

(The machine is shared and heavily loaded, so the first two `-j8` attempts were OOM-killed at 36 % and 94 %;
re-running with `LZ_JOBS=4`/`6` into the same build dir completed. Nothing about the sources changed because of
that - the same command re-run is what the numbers below come from.)

**2. `git diff --stat` - exactly the 3 files.**

```
$ git diff --stat
 include/CopilotClient.h              |  31 +++
 src/core/CopilotClient.cpp           |  81 +++++++-
 tests/src/core/CopilotClientTest.cpp | 363 +++++++++++++++++++++++++++++++++++
 3 files changed, 466 insertions(+), 9 deletions(-)
```

All 22 slots of the final binary, the 18 WP-1066 ones unchanged and the 4 new ones (`QT_QPA_PLATFORM=offscreen`;
the WP-1066 slots print nothing, so only their `PASS` lines are shown here in full):

```
$ $B/tests/CopilotClientTest
PASS   : CopilotClientTest::testSettings()
PASS   : CopilotClientTest::testLocalRequestAndAnswer()
PASS   : CopilotClientTest::testLocalRequestWithoutSystem()
PASS   : CopilotClientTest::testClaudeRequestAndAnswer()
PASS   : CopilotClientTest::testClaudeRequestWithoutSystem()
PASS   : CopilotClientTest::testTrailingSlashes()
PASS   : CopilotClientTest::testErrorsBeforeSending()
PASS   : CopilotClientTest::testCannotReach()
PASS   : CopilotClientTest::testHttpStatus()
PASS   : CopilotClientTest::testInvalidJson()
PASS   : CopilotClientTest::testClaudeStopReasons()
PASS   : CopilotClientTest::testEmptyAnswer()
PASS   : CopilotClientTest::testTimeout()
PASS   : CopilotClientTest::testCancel()
PASS   : CopilotClientTest::testCancelBeforeDeferredError()
PASS   : CopilotClientTest::testAskWhileBusy()
PASS   : CopilotClientTest::testDestroyBusyClient()
PASS   : CopilotClientTest::testKeyIsNeverShown()
QINFO  : CopilotClientTest::testMultiTurnLocalBody() local 3-turn body: {"max_tokens":4096,"messages":[{"content":"SYS","role":"system"},{"content":"a","role":"user"},{"content":"b","role":"assistant"},{"content":"c","role":"user"}],"model":"local"}
PASS   : CopilotClientTest::testMultiTurnLocalBody()
QINFO  : CopilotClientTest::testMultiTurnClaudeBody() claude 3-turn body: {"max_tokens":16000,"messages":[{"content":"a","role":"user"},{"content":"b","role":"assistant"},{"content":"c","role":"user"}],"model":"claude-opus-5-5","system":"SYS"}
PASS   : CopilotClientTest::testMultiTurnClaudeBody()
... (the QINFO lines of testSingleTurnMatchesQuestion and of testTurnRefusals, both below in full)
PASS   : CopilotClientTest::testTurnRefusals()
Totals: 24 passed, 0 failed, 0 skipped, 0 blacklisted, 7162ms
```

The two 3-turn bodies above are what the fake server received, read out of the recorded request (`request.mid(
request.indexOf("\r\n\r\n") + 4)`); they are the byte sequences the task file states, and the slot compares them
with `QCOMPARE`. The Claude slot also compares `x-api-key: secret-claude-key`, `anthropic-version: 2026-10-21`,
no `authorization`, and that no message inside `messages` has role `system`.

Both are the byte sequences the task file states, read out of the recorded request (`request.mid(
request.indexOf("\r\n\r\n") + 4)`), and the Claude slot also compares `x-api-key: secret-claude-key`,
`anthropic-version: 2026-10-21`, no `authorization`, and that no message inside `messages` has role `system`.

Every refusal text, in the order the slot walks them:

```
$ $B/tests/CopilotClientTest testTurnRefusals
QINFO  : CopilotClientTest::testTurnRefusals() refusal: no question
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role: tool          <- middle turn
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role: system        <- last turn, rule 5 beats rule 6
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role: User
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role: assistant     <- role "assistant "
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role:               <- empty role, trailing space
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role: tool          <- single turn: rule 5 before rule 6
QINFO  : CopilotClientTest::testTurnRefusals() refusal: turns must start and end with a user turn   <- {assistant}
QINFO  : CopilotClientTest::testTurnRefusals() refusal: turns must start and end with a user turn   <- {assistant, user}
QINFO  : CopilotClientTest::testTurnRefusals() refusal: turns must start and end with a user turn   <- {user, assistant}
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid copilot URL: ftp://127.0.0.1:8080   <- WP-1066 check first
QINFO  : CopilotClientTest::testTurnRefusals() refusal: no Claude API key set                       <- WP-1066 check first
QINFO  : CopilotClientTest::testTurnRefusals() refusal: invalid turn role: [key]                   <- redacted like every failure
PASS   : CopilotClientTest::testTurnRefusals()
PASS   : CopilotClientTest::cleanupTestCase()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 3263ms
```
(the `// <-` notes are added here for reading; the lines above them are verbatim test output)

Each case asserts `failed.count() == 0` right after `ask()` (never emitted from inside it), `isBusy()` true until
the signal, exactly one `failed` and no `finished` afterwards, and `server.requestCount() == 0` - nothing at all
went out. The slot ends with `cancel()` before the event loop got a refusal (no signal at all) and with the client
asking again after a refusal, successfully, with a four-turn conversation of four `user` turns in a row (no
alternation rule).

**3. The bytes `testSingleTurnMatchesQuestion` compares, both providers, and the empty question.**

```
$ $B/tests/CopilotClientTest testSingleTurnMatchesQuestion
QINFO  : CopilotClientTest::testSingleTurnMatchesQuestion() question overload body: {"max_tokens":4096,"messages":[{"content":"SYS","role":"system"},{"content":"QUES","role":"user"}],"model":"local"}
QINFO  : CopilotClientTest::testSingleTurnMatchesQuestion() one-turn list body:    {"max_tokens":4096,"messages":[{"content":"SYS","role":"system"},{"content":"QUES","role":"user"}],"model":"local"}
QINFO  : CopilotClientTest::testSingleTurnMatchesQuestion() question overload body: {"max_tokens":16000,"messages":[{"content":"QUES","role":"user"}],"model":"claude-opus-5-5","system":"SYS"}
QINFO  : CopilotClientTest::testSingleTurnMatchesQuestion() one-turn list body:    {"max_tokens":16000,"messages":[{"content":"QUES","role":"user"}],"model":"claude-opus-5-5","system":"SYS"}
QINFO  : CopilotClientTest::testSingleTurnMatchesQuestion() empty question body: {"max_tokens":4096,"messages":[{"content":"","role":"user"}],"model":"local"}
PASS   : CopilotClientTest::testSingleTurnMatchesQuestion()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 258ms
```

The slot compares the two byte sequences with `QCOMPARE(byTurns, byQuestion)` (so "equal" is asserted, not just
printed) and against the two byte sequences the task file captured on the base, both of which are unchanged.
Both pairs above are byte-identical; the empty question is still sent.

**4. `git diff` of the test file adds lines only.**

```
$ git diff -- tests/src/core/CopilotClientTest.cpp | grep -c '^-[^-]'
0
$ git diff --numstat -- tests/src/core/CopilotClientTest.cpp
363	0	tests/src/core/CopilotClientTest.cpp
```

**5. One real 3-turn conversation against the local model on 127.0.0.1:8080.**

A test-only slot added on top of the four, run, and deleted again. Turn 1 is the copilot context of
`data/projects/demos/Ashore.mmpz` read as the file stands (`$B/lmms copilot-context data/projects/demos/Ashore.mmpz`,
tempo 140, tracks Pad -> 8, Arp -> 6, Arp Bass -> 7, mixer channels 0 Master, 1 Kick, 2 Clap, 3 Snare, 4 HiHat,
5 Crash, 6 Arp, 7 Arp Bass, 8 Pad), turn 2 an assistant answer, turn 3 the follow-up that only makes sense with
turn 2 - so the answer needs both earlier turns:

```
turn 1 (user):      "Project facts read from Ashore.mmpz ... Arp -> 6 ... Mixer channels: 0 Master, 1 Kick, ... 6 Arp, ..."
turn 2 (assistant): "The lead of this project is the Arp track."
turn 3 (user):      "Which mixer channel is that lead track routed to? Answer with the channel number only."

$ QT_QPA_PLATFORM=offscreen DZ_TURN1=/tmp/wp1075_probe_turn1.txt $B/tests/CopilotClientTest testRealLocalModelProbe
QINFO  : CopilotClientTest::testRealLocalModelProbe() PROBE ANSWER: 6
PASS   : CopilotClientTest::testRealLocalModelProbe()
```

`6` is the Arp channel: nothing but turn 2 says which track is the lead, and only turn 1 gives its channel. The
answer came in 2.6 s, one request, and the slot was deleted afterwards (`grep -n "PROBE" tests/src/core/
CopilotClientTest.cpp` is empty, and the diff above is the tree after that deletion).

The unchanged one-question path on the same project:

```
$ $B/lmms copilot-ask "data/projects/demos/Ashore.mmpz" "What is the tempo of this project? Answer with the number only."
140
```

### WP-1066 rules, re-checked in the source
```
$ grep -nE "qDebug|qWarning|qInfo|qCritical|printf|std::cout|std::cerr|puts|QEventLoop|processEvents|waitForReadyRead|waitForFinished" src/core/CopilotClient.cpp
(no output)
```

### Notes / PROPOSE
- Nothing outside the 3 files needed to change; no `PROPOSE:` note.
- Turns are not stored anywhere, as the spec says: the caller keeps them (C5 / the CLI session come later).
- Git: branch `wp-1075-copilotclient-multi-turn-ask` from the integration base `a7a4c697a`, one commit
  `WP-1075: copilot multi-turn ask - CopilotTurn and ask() with a turn list`, staged by explicit path.
  Not pushed, not merged.
