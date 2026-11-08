"""Splits FMA small into the indexed catalogue and tracks kept out, and builds the index.

    python -m echo_eval.prepare

FMA small: 8,000 clips of 30 s from the Free Music Archive (Defferrard et al., ISMIR 2017),
eight genres, each track under the licence its artist chose (mostly Creative Commons).

* about 7,000 tracks go into the index ("in the database");
* the rest, by other artists, are kept out: half to calibrate the match threshold, half to
  measure false matches.

Writes data/catalogue.json (the indexed tracks, in index order), data/split.json,
data/index.bin and data/prints.bin (all fingerprints, for the scaling test).
"""
from __future__ import annotations

import csv
import json
import subprocess
import sys

import numpy as np

from .engine import ROOT

DATA = ROOT / "data"
SEED = 2026


def cli() -> str:
    for p in [ROOT / "build" / "Release" / "echo-cli.exe", ROOT / "build" / "echo-cli"]:
        if p.exists():
            return str(p)
    raise FileNotFoundError("build echo-cli first")


def metadata() -> dict[int, dict]:
    """tracks.csv has three header rows (group, field, 'track_id'); returns small-subset tracks."""
    path = DATA / "fma_metadata" / "tracks.csv"
    with open(path, encoding="utf-8", newline="") as f:
        r = csv.reader(f)
        top, sub = next(r), next(r)
        next(r)
        cols, last = [], ""
        for a, b in zip(top, sub):
            last = a or last
            cols.append(f"{last}.{b}")
        idx = {c: i for i, c in enumerate(cols)}
        out = {}
        for row in r:
            if row[idx["set.subset"]] != "small":
                continue
            tid = int(row[0])
            out[tid] = {
                "fma_id": tid,
                "title": row[idx["track.title"]],
                "artist": row[idx["artist.name"]],
                "album": row[idx["album.title"]],
                "genre": row[idx["track.genre_top"]],
                "license": row[idx["track.license"]],
                "url": f"https://freemusicarchive.org/track/{tid}",
            }
    return out


def main():
    meta = metadata()
    files = {int(p.stem): p for p in (DATA / "fma_small").rglob("*.mp3")}
    ids = sorted(set(meta) & set(files))
    print(f"{len(meta)} tracks in the metadata, {len(files)} audio files, {len(ids)} with both")
    # Split by artist, not by track: FMA holds the same recording under several ids (re-uploads,
    # instrumental and vocal versions, remixes, shared samples), nearly always by the same
    # artist. A track "not in the database" must really not be, so every artist goes wholly to
    # one side. Artists are drawn in random order until the index has 7,000 tracks; the remaining
    # artists are dealt alternately to calibration and unknown.
    by_artist: dict[str, list[int]] = {}
    for t in ids:
        by_artist.setdefault(meta[t]["artist"].strip().lower(), []).append(t)
    rng = np.random.default_rng(SEED)
    artists = sorted(by_artist)
    db, rest = [], []
    for a in rng.permutation(len(artists)):
        tracks = by_artist[artists[a]]
        if len(db) + len(tracks) <= 7000 or not db:
            db += tracks
        else:
            rest.append(tracks)
    calib, unknown = [], []
    for k, tracks in enumerate(rest):
        (calib if len(calib) <= len(unknown) else unknown).extend(tracks)
    db = [int(t) for t in rng.permutation(db)]
    print(f"artists: {len(artists)}; indexed {len(db)} tracks, calibration {len(calib)}, unknown {len(unknown)}")
    (DATA / "split.json").write_text(json.dumps({"seed": SEED, "db": db, "calibration": calib, "unknown": unknown}))
    (DATA / "db_files.txt").write_text("\n".join(str(files[t]) for t in db) + "\n", encoding="utf-8")
    (DATA / "catalogue.json").write_text(json.dumps([meta[t] for t in db], indent=0, ensure_ascii=False), encoding="utf-8")
    out = subprocess.run([cli(), "index", "--list", str(DATA / "db_files.txt"), "--out", str(DATA / "index.bin"), "--dump", str(DATA / "prints.bin")],
                         capture_output=True, text=True)
    if out.returncode != 0:
        print(out.stderr)
        sys.exit(1)
    stats = json.loads(out.stdout)
    print(stats)
    (ROOT / "results").mkdir(exist_ok=True)
    (ROOT / "results" / "index_build.json").write_text(json.dumps(stats, indent=1))


if __name__ == "__main__":
    main()
