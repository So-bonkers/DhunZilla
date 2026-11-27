# dz/ — DhunZilla additions to the LMMS fork

- `docs/PLAN.md` — how DhunZilla's AI features land on LMMS (phases, mapping, decisions).
- `tools/stems_to_lmms.py` — AI sidecar stem bundle (`stems.json`) → LMMS project, one sample track + mixer channel
  per stem, optional `--residual` track (source minus stems) so the tracks sum exactly to the source.
- `tools/wavio.py` — minimal WAV reader used by the tools (numpy).
