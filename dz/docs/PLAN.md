# Plan: DhunZilla's signature features on an LMMS fork

Status: adopted 2026-11-30 (ADR-0001). Supersedes the JUCE GUI track (old ADR-0007). Progress last updated 2026-12-12
(see §3a).
Source of the feature list: `ai-daw-plan.md` §5 (tiers 1–3) and §5b (generation layer).

## 1. Shape of the system

```
 LMMS fork (Qt GUI + engine, GPLv2+)            Python AI sidecar (existing, unchanged API)
 ├─ stock LMMS: playlist, pattern editor,       ├─ HTTP job API: separate / transcribe / generate
 │  piano roll, mixer, sampler, synths, export  ├─ backends: demucs, basic-pitch, ace-step, ...
 ├─ NEW src/ai/: sidecar client (Qt network),   ├─ model manager + manifest + provenance.json
 │  job panel, context-menu actions             └─ stems.json bundle (docs/spec/stem-bundle.md)
 ├─ NEW command layer: named, validated ops            ▲
 │  over LMMS models, each one undo checkpoint         │ HTTP on 127.0.0.1 (spawned with --port 0)
 └─ NEW MCP / local socket over the command layer ─────┘
 Headless: `lmms render` + XML project files = what the loop's hidden checks run against.
```

- **We own:** the AI sidecar (kept as is), an `ai/` module inside LMMS, a command layer, the importers, and the loop harness.
- **We inherit and leave alone:** the audio engine, editors, instruments, effects, file I/O, packaging CI.
- **Rule from the old plan, kept:** AI output = new clip/track/stem in the project, always undoable, never destructive.

## 2. Where AI data lives

LMMS ignores unknown XML elements in a project and drops them on save (checked: `Song::loadSettings` only reads
known nodes). So AI artifacts cannot just be stuffed into the `.mmp`.

- **v0 (now):** a `<project>.ai/` folder next to the project: one folder per job (stems, `stems.json`,
  `provenance.json`, transcripts). Clips point at files in it. Works with stock LMMS, survives saves.
- **v1 (fork change):** a real `<aidata>` element in `Song` save/load listing jobs, provenance and which clips
  came from which job. One small, upstreamable core patch. Needed for "regenerate this clip" and provenance UX.

## 3. Feature-by-feature mapping

Effort = rough loop-weeks at today's pace; LMMS-side GUI work counted in.

| Feature (plan tier) | LMMS building blocks we reuse | What we add | Effort |
|---|---|---|---|
| **Stem split** (T1) | sample tracks, mixer channels, sample clips | ✅ spike done (`tools/stems_to_lmms.py`). ✅ in the GUI (2026-12-01): right-click a sample clip → "Split stems" → background job → tracks appear, split clip muted. Still open: a shared job panel | 2–3 |
| **Audio → MIDI** (T1) | instrument tracks, MIDI clips, piano roll, MidiImport plugin | basic-pitch job on a clip or stem → new instrument track with notes (write notes directly, not via .mid, to keep provenance) | 2 |
| **Split-then-transcribe** (T1 combo) | the two above | one action: split, then transcribe chosen stems | 1 |
| **Key / BPM detect on import** (T1) | song tempo, piano-roll scale/key marking (1.3 has scales/keymaps) | analysis job (tempo, key, chords) → offer to set tempo + mark scale; the spike needed this already (tempo was guessed) | 2 |
| **Sing/hum → instrument** (T1) | per-note detuning automation, velocity, any LMMS synth | monophonic pitch track → notes + per-note pitch bends + velocity; quantize-strength slider | 2–3 |
| **Noise removal / de-reverb** (T1) | sample clips | offline job on a clip → new clip next to it (original kept, muted) | 1–2 |
| **Semantic sample browser** (T1) | file browser sidebar | embedding index job + a search box in the sidebar ("snares like this") | 3 |
| **Text → loop at playhead** (T2) | sample clips, song tempo/key | generate job with project tempo/key/length → clip at playhead | 2 |
| **Repaint / extend region** (T2) | playlist selection | select bars → regenerate just that range → new clip, old one kept muted | 2–3 |
| **Best-of-N + scoring** (T2) | — | N candidates scored by existing analysis tools; chooser dialog with A/B playback | 2 |
| **Prompt → editable song** (T2 killer demo) | everything above | generate → stem split → transcribe → full project, as one job chain | 2 (after the rest) |
| **Beatbox → drums, groove transplant** (T2) | pattern editor, Kicker/AudioFileProcessor kits | onset + classify → pattern steps; groove template → note timing | 3 each |
| **Mix assistant v1** (T2) | mixer, LMMS EQ/compressor plugins | analysis vs reference → suggested mixer/FX changes as previewed, undoable ops | 3 (needs command layer) |
| **Copilot** (T3) | `rendertracks`, AutomatableModel names/ranges, ProjectJournal | see §4b: read-only Q&A first, then suggest-and-apply ops | v0 3, v1 with §4 |
| **NL editing, MCP** (T3) | ProjectJournal (undo) | **command layer** (see §4) + MCP/local socket server inside LMMS; read-only first, writes behind diff preview + consent | 6–8 |
| **AI singer / voice conversion, realtime AI FX** (T2/T3) | effect plugin API | later; realtime path needs a native effect plugin, not the sidecar | later |

## 3a. Progress (2026-12-12)

What is merged into the fork (`main`), by feature. WP ids are the loop's work packages (agent-build-kit/loop-lmms/backlog.tsv).
"Real run" = the planner's check on real recordings before merge (`e2e/real_runs.tsv`).

| Feature | Done (in `main`) | In progress / queued |
|---|---|---|
| **Stem split** (T1) | ✅ **Usable in the GUI.** Sidecar client (1005), stem bundle read/verify (1003, 1018), stems → tracks (1004), `lmms importstems` CLI (1006, 1007), StemSplitJob (1011, 1025, 1026, 1035), "Split stems" menu action with progress, split clip muted (1012, 1034) | shared job panel: not started |
| **Audio → MIDI** (T1) | ✅ **Usable in the GUI.** MIDI reader (1031), TranscribeJob (1032, 1043, 1044), pitch range (1045), notes → instrument track (1024), "Audio to MIDI" menu action with progress (1033, real run PASS 2026-12-11) | — |
| **Split-then-transcribe** (T1 combo) | building blocks above | split into 3 packages (one window was over the size cap): 1055 shared progress-window base (drafting), 1056 window + split step, 1053 transcribe chain |
| **Key / BPM detect** (T1) | ✅ **Usable in the GUI.** Tempo of audio (1022, kept at that version by 1047 after two tuning attempts failed on unseen songs), "Detect tempo" with "Set project tempo" (1027); key of notes (1020, 1042) and of a MIDI clip with "Mark in piano roll" (1028, 1029); key of audio (1030, 1036, 1046, 1054) and "Detect key" on a sample clip (1050, real run PASS 2026-12-11) | chords: 1061 queued. "On import" (automatic offer when a file is dropped in): not planned yet |
| **Sing/hum → instrument** (T1) | pitch track (1039), pitch track → notes (1040, real run PASS 2026-12-11 with a one-semitone tolerance), quantize with strength (1019, 1048) | "Sing to notes" menu action with quantize slider (1049): implemented, waiting for its real run. Velocity from loudness (1057), per-note pitch bends (1058, 1059) and both in the window (1060): queued |
| **Noise removal / de-reverb** (T1) | — | in-house `reduceNoise()` (1051): first version failed its real run on recorded room/traffic noise (2026-12-11), revised version being implemented; "Remove noise" menu action (1052) after it. De-reverb: not planned yet |
| **Semantic sample browser** (T1) | — | in-house "find samples that sound like this one" first (no sidecar): fingerprint (1062), folder index (1063), "Find similar samples" in the file browser (1064). Text search ("snares like this") needs an embedding model: later |
| **AI data (§2)** | `<aidata>` element survives load/save (1002); typed provenance records in it (1016) — i.e. v1, not the v0 `.ai/` folder | wiring the jobs to write provenance records: not started |
| **Copilot (§4b)** | read side, all headless: `projectSummary()` (1013), `controlCatalog()` (1014), `analyzeAudio()` (1015), BS.1770 loudness (1017), band energies (1021), `diffProjectSummaries()` (1023) | the panel itself: deliberately after the T1 features (owner, 2026-12-02) |
| **Command layer (§4), T2, T3** | — | not started |
| **Fork fixes** | headless `lmms resave` (1001); project load hang (1008); render abort at exit (1009); sample-track render repeatability (1010); mixer channel creation race (1038) | upstream later (owner decision 2) |

Phases: **A done** (fork, CI, loop retargeted: 50 WPs merged, drafted and implemented by the local model). **B done** except
the job panel, the `.ai/` folder (v1 `<aidata>` was built instead) and moving the sidecar into the repo. **C in progress**:
detection done; sing/hum and noise removal under way; copilot panel waits for the T1 features. D–F not started.

## 4. The one big new piece: a command layer

LMMS has no scripting API; every edit is GUI code mutating models directly. NL editing, the assistant, MCP and
the mix assistant all need **named ops** ("set mixer channel 3 volume to -4 dB", "add clip", "quantize notes")
that are validated, applied as one undo step, and can be previewed as a diff.

- Port the *design* of DhunZilla's ops/journal (op table, validation, all-or-nothing journals, `diff` preview), not its code.
- Build it inside the fork as `src/core/commands/`, each op calling existing LMMS model methods + one journal checkpoint.
- Headless twin: the same ops applied to a project file from the command line (`lmms apply proj.mmp ops.json`), which
  is also how the loop tests them.
- This is the largest risk item. Upstream LMMS may want it too; worth asking them early.

## 4b. The copilot (session-aware assistant)

Plan §5 tier 3: "copilot that knows your session" + in-app assistant (*"I don't like this recording"* →
*"raise the high-pass to 80 Hz on Vocals — apply?"*). On LMMS it splits into three parts:

| Part | How on LMMS | Needs |
|---|---|---|
| **Read the session** | project state from the saved XML (v0) / command-layer read ops (v1): tracks, clips, mixer routing, FX chains + params, tempo, key, selection. Sound: `lmms rendertracks` renders every track to its own file → our analysis tools per track (loudness, spectrum, clipping, masking between tracks) | `rendertracks` + analysis CLIs (exist) |
| **Action catalog** | generated, not hand-written: every LMMS control is an `AutomatableModel` with display name, range and unit → walk the models to emit a catalog in user language | small fork addition |
| **Answer** | dockable chat panel (Qt dock / MDI window like the other editors); local LLM by default (Strata Qwen during dev), user API key optional; retrieval over the catalog + session summary | `ai/` module |
| **Act** | proposes command-layer ops → diff preview → one-click apply = one undo step; never acts without confirmation | command layer (§4) |

Stages: **v0 read-only Q&A** (no command layer needed) → phase C · **v1 suggest + apply** → phase D, with the
command layer · **v2** = same ops over MCP for external models. Later: fine-tune a small model on opt-in user phrasings.
Loop checks: fixed projects + questions with machine-checkable answers ("which track clips?", "which two tracks
mask each other below 200 Hz?"), and for v1 the proposed ops must validate and their `diff` must match the expected change.

## 5. What happens to existing DhunZilla work

- **Keep:** AI sidecar (jobs, backends, model manager, stem bundle, provenance), analysis/loudness CLIs as
  scoring tools, the loop and its tooling, specs for ops/journal as design input.
- **Park/archive:** the C++ engine (ops, mixer, sampler, render) and the JUCE app. Keep the repo; stop new WPs there.
- **Loop retargeting** (do first, it's the experiment): a `dz-build` equivalent for the fork, hidden checks built on
  `lmms render` with tolerance goldens (renders vary by ≤1 LSB; output is 2 samples late), XML assertions on saved
  projects, and `QT_QPA_PLATFORM=offscreen` widget snapshots for GUI WPs.

## 6. Phases

| Phase | Weeks | Deliverable | Exit check |
|---|---|---|---|
| **A. Fork + harness** | 1–2 | GitHub fork, CI build, FFTW startup fix, loop skill/check templates for LMMS, 2–3 trial WPs | trial WPs measured: pass rate and minutes/WP vs the DhunZilla baseline |
| **B. AI module v0** | 3–4 | sidecar spawn/client in LMMS, job panel, in-app stem split, `.ai/` folder, audio→MIDI | "drop a song in → split → transcribe the bass → play it on a synth" in the GUI |
| **C. Detect + hum + copilot v0** | 4–5 | key/BPM detection, sing/hum → instrument, noise removal, read-only copilot panel (§4b) | demo video of hum → bassline; copilot answers "what's clipping / what's muddy" correctly on fixture projects |
| **D. Command layer + copilot v1 + MCP v0** | 6–8 | named ops, undo, headless `apply`, copilot suggest-and-apply, MCP read-only + previewed writes | copilot fixes a fixture mix issue in one confirmed click; an external model builds a 4-bar beat through MCP |
| **E. Generation** | 4–6 | text → loop, repaint/extend, best-of-N, prompt → editable song | ≤60 s prompt → editable session on the DGX |
| **F. Assistant + polish** | ongoing | in-app assistant, mix assistant, semantic browser, packaging | public build |

## 7. Owner decisions (2026-11-30, see docs/adr/0001-lmms-fork-as-base.md)

1. **Fork home and name:** GitHub repository `DhunZilla`; the from-scratch repository is now `DhunZilla-archive`.
2. **Upstream policy:** nothing goes to LMMS until our features are done and thoroughly tested; then the generic fixes together.
3. **Qt5 vs Qt6:** Qt5 for now; Qt6 is built and tested at each milestone.
4. **Sidecar:** moves into this repository; the old engine and app stay in the archive. (Not done yet, 2026-12-12.)
5. **ADR-0007 (JUCE):** superseded by ADR-0001 here.

Later (2026-12-02): finish all T1 features before the copilot.

## 8. Risks

- **Agents in a large codebase:** LMMS is far bigger than DhunZilla; WPs need tight file scopes and recall notes
  per subsystem, or Qwen pass rates drop. Phase A measures this before anything else is committed to.
- **GUI checks:** offscreen Qt snapshots are untested here; if they don't work, GUI WPs need a different check.
- **Upstream drift:** LMMS master moves (1.3 in alpha). Rebase monthly; keep our core patches few and small.
- **Licence:** the fork is GPLv2+; the sidecar stays a separate process. Model licences unchanged from the old plan.
