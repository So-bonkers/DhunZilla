#!/usr/bin/env python3
"""Turn a sidecar stem bundle (stems.json, docs/spec/stem-bundle.md) into an LMMS project.

One sample track per stem, all clips at bar 1 (stems are sample-aligned), each track on its own
mixer channel named after the stem and sent to Master. Writes LMMS project format version 31
(what LMMS 1.3.0-alpha saves). Stdlib only.

usage: stems_to_lmms.py STEMS_JSON -o OUT.mmp [--bpm 120] [--source ORIGINAL.wav]
  --source adds the original mix as a muted reference track (A/B against the stems).
"""
from __future__ import annotations

import argparse
import json
import math
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

TICKS_PER_BEAT = 48  # LMMS DefaultTicksPerBar (192) / 4
COLORS = {"drums": "#e5a33b", "bass": "#4fa3e0", "vocals": "#e0507a", "other": "#7dd3c8"}


def ticks_for(frames: int, sample_rate: int, bpm: float) -> int:
    return max(1, math.ceil(frames / sample_rate * bpm / 60.0 * TICKS_PER_BEAT))


def write_residual(bundle: dict, base: Path, source: Path, out: Path) -> tuple[float, float]:
    """residual = source - sum(stems), float32 WAV. Returns (stems-only error dB, with-residual error dB)."""
    import struct

    import numpy as np
    sys.path.insert(0, str(Path(__file__).parent))
    import wavio
    mix, sr = wavio.read(str(source))
    if sr != int(bundle["sample_rate"]):
        raise ValueError(f"source rate {sr} != stems rate {bundle['sample_rate']}")
    total = sum(wavio.read(str(base / s["file"]))[0] for s in bundle["stems"])
    n = min(len(mix), len(total))
    res = (mix[:n] - total[:n]).astype("<f4")
    ch = res.shape[1]
    data = res.tobytes()
    hdr = (b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt "
           + struct.pack("<IHHIIHH", 16, 3, ch, sr, sr * ch * 4, ch * 4, 32)
           + b"data" + struct.pack("<I", len(data)))
    out.write_bytes(hdr + data)
    db = lambda e: 20 * math.log10(max(float(np.sqrt((e ** 2).mean())), 1e-12) / float(np.sqrt((mix[:n] ** 2).mean())))
    return db(mix[:n] - total[:n]), db(mix[:n] - total[:n] - res.astype(float))


def build(bundle: dict, base: Path, bpm: float, source: Path | None,
          residual: Path | None = None) -> ET.Element:
    if bundle.get("schema") != 1:
        raise ValueError(f"unsupported stems.json schema {bundle.get('schema')!r} (want 1)")
    sr, frames = int(bundle["sample_rate"]), int(bundle["frames"])
    length = ticks_for(frames, sr, bpm)

    root = ET.Element("lmms-project", {"version": "31", "type": "song", "creator": "LMMS",
                                       "creatorversion": "1.3.0-alpha"})
    ET.SubElement(root, "head", {"bpm": f"{bpm:g}", "timesig_numerator": "4",
                                 "timesig_denominator": "4", "mastervol": "100", "masterpitch": "0"})
    song = ET.SubElement(root, "song")
    tc = ET.SubElement(song, "trackcontainer", {"type": "song", "visible": "1"})

    tracks = [(s["name"], (base / s["file"]).resolve(), False) for s in bundle["stems"]]
    if residual is not None:
        tracks.append(("residual", residual.resolve(), False))
    if source is not None:
        tracks.append(("original mix", source.resolve(), True))
    for wav, in ((t[1],) for t in tracks):
        if not wav.is_file():
            raise FileNotFoundError(f"stem file not found: {wav}")

    for ch, (name, wav, muted) in enumerate(tracks, start=1):
        color = COLORS.get(name, "#9aa0a6")
        tr = ET.SubElement(tc, "track", {"type": "2", "name": name, "muted": str(int(muted)),
                                         "solo": "0", "color": color})
        st = ET.SubElement(tr, "sampletrack", {"vol": "100", "pan": "0", "mixch": str(ch)})
        ET.SubElement(st, "fxchain", {"enabled": "0", "numofeffects": "0"})
        ET.SubElement(tr, "sampleclip", {"pos": "0", "len": str(length), "off": "0", "muted": "0",
                                         "src": str(wav), "autoresize": "1", "name": name})

    mixer = ET.SubElement(song, "mixer", {"visible": "1"})
    master = ET.SubElement(mixer, "mixerchannel", {"num": "0", "name": "Master", "muted": "0",
                                                   "soloed": "0", "volume": "1"})
    ET.SubElement(master, "fxchain", {"enabled": "0", "numofeffects": "0"})
    for ch, (name, _wav, _m) in enumerate(tracks, start=1):
        mc = ET.SubElement(mixer, "mixerchannel", {"num": str(ch), "name": name, "muted": "0",
                                                   "soloed": "0", "volume": "1",
                                                   "color": COLORS.get(name, "#9aa0a6")})
        ET.SubElement(mc, "fxchain", {"enabled": "0", "numofeffects": "0"})
        ET.SubElement(mc, "send", {"channel": "0", "amount": "1"})
    ET.SubElement(song, "timeline", {"lp0pos": "0", "lp1pos": str(length), "lpstate": "0"})
    ET.SubElement(song, "controllers")
    return root


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("stems_json", type=Path)
    ap.add_argument("-o", "--out", type=Path, required=True)
    ap.add_argument("--bpm", type=float, default=120.0)
    ap.add_argument("--source", type=Path, default=None)
    ap.add_argument("--residual", action="store_true",
                    help="add a 'residual' track = source - sum(stems), so all tracks sum to the source "
                         "exactly (needs --source and numpy)")
    a = ap.parse_args(argv)
    try:
        bundle = json.loads(a.stems_json.read_text())
        res_path = None
        if a.residual:
            if a.source is None:
                raise ValueError("--residual needs --source")
            res_path = a.out.with_name(a.out.stem + "_residual.wav")
            before, after = write_residual(bundle, a.stems_json.parent, a.source, res_path)
            print(f"stems alone vs source: {before:.1f} dB; with residual: {after:.1f} dB")
        root = build(bundle, a.stems_json.parent, a.bpm, a.source, res_path)
    except (OSError, ValueError, KeyError, FileNotFoundError) as exc:
        print(f"stems_to_lmms: {exc}", file=sys.stderr)
        return 2
    ET.indent(root)
    a.out.write_text("<?xml version='1.0'?>\n<!DOCTYPE lmms-project>\n"
                     + ET.tostring(root, encoding="unicode") + "\n")
    print(f"wrote {a.out} ({len(bundle['stems'])} stems, {a.bpm:g} bpm)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
