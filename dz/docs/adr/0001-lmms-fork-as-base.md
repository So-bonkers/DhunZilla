# ADR-0001: DhunZilla is built on an LMMS fork

**Status:** Accepted · 2026-11-30 · decided by the product owner.
**Supersedes:** ADR-0007 (JUCE 9 for the GUI shell and live audio) of the earlier from-scratch DhunZilla repository.

## Decision
1. **Base and home.** DhunZilla is a fork of LMMS (GPLv2+) with LMMS's own engine and Qt GUI. The code lives in the GitHub
   repository `DhunZilla`; the earlier from-scratch implementation is kept as `DhunZilla-archive`.
2. **Upstream.** Nothing is sent to LMMS until our features are implemented and thoroughly tested. Until then generic
   fixes stay small and separate, so that they can be offered together later.
3. **Qt.** Qt5 for now. The same code is built and tested on Qt6 at each milestone (see Evidence). We move when upstream's
   Linux builds do, or before the first public release.
4. **AI sidecar.** It moves into this repository and stays a separate process behind its HTTP API. (Follows from 1: an archived
   repository is read-only.)
5. **JUCE** is no longer used: the JUCE GUI and the from-scratch engine are retired with the archived repository.

## Evidence for 3 (commit daad14d09, Linux arm64, Qt 5.15.13 and Qt 6.4.2, VST and SWH off)
- Compiles unchanged on both; 0 warnings on Qt5, 11 deprecation warnings on Qt6, in four LMMS files.
- All 26 unit tests pass on both. Three demos re-saved and one stem import: no difference apart from XML attribute order.
- Renders: three demos and a stem project agree to 1 LSB or better between the two. Two demos vary as much between two
  runs on the same Qt (no conclusion); one demo renders silence here on both (no conclusion).
- Not covered: the look and feel of the GUI, VST, and Qt versions after 6.4.
