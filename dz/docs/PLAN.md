# Plan: DhunZilla's signature features on an LMMS fork

Status: draft for owner review, 2026-11-27. Supersedes the JUCE GUI track (ADR-0007) once the fork is confirmed.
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
| **Stem split** (T1) | sample tracks, mixer channels, sample clips | ✅ spike done (`tools/stems_to_lmms.py`: track + mixer channel per stem, residual track so the sum is exact). Next: right-click audio clip → "Split stems" → background job → tracks appear; job panel with progress | 2–3 |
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

## 7. Decisions needed from the owner

1. **Fork home and name:** a GitHub fork of LMMS/lmms under your account, branded DhunZilla? (Affects the
   About box, file associations and update channel.)
2. **Upstream policy:** send generic fixes (FFTW stall, `<aidata>` hook, command layer) to LMMS, or keep a private
   fork? Upstreaming cuts rebase cost; it also takes review time.
3. **Qt5 vs Qt6:** LMMS's Qt6 build is "experimental". Stay on Qt5 (default, what we built) for now?
4. **openpattern repo:** archive the engine/app and keep the sidecar there, or move the sidecar into the fork repo?
5. **ADR-0007 (JUCE):** supersede with a new ADR "LMMS fork as base" once 1–4 are answered.

## 8. Risks

- **Agents in a large codebase:** LMMS is far bigger than DhunZilla; WPs need tight file scopes and recall notes
  per subsystem, or Qwen pass rates drop. Phase A measures this before anything else is committed to.
- **GUI checks:** offscreen Qt snapshots are untested here; if they don't work, GUI WPs need a different check.
- **Upstream drift:** LMMS master moves (1.3 in alpha). Rebase monthly; keep our core patches few and small.
- **Licence:** the fork is GPLv2+; the sidecar stays a separate process. Model licences unchanged from the old plan.
