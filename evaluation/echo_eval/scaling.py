"""Search time against index size.

    python -m echo_eval.scaling

Real indexes of 500 to 7,000 tracks (subsets of the catalogue, from the saved fingerprints), and
larger synthetic ones (14,000 to 56,000 tracks) made by adding copies of the real fingerprints
with every frequency bin shifted, which gives new hashes with the same statistics (how often
each hash occurs, gaps, density). The synthetic part says how the cost grows; it is not music.

The queries are the same for every size: 5 s from 200 indexed tracks (among the first 500, so
they are in every index), clean and with pink noise at 5 dB. Fingerprinting is done once; the
times are of the search alone. Writes results/scaling.json and docs/scaling.png.
"""
from __future__ import annotations

import json
import time

import numpy as np

from . import degrade
from .engine import HASH_DTYPE, ROOT, Index, decode, fingerprint, read_dump
from .evaluate import files

DATA, RESULTS, DOCS = ROOT / "data", ROOT / "results", ROOT / "docs"


def shifted(h: np.ndarray, shift: int) -> np.ndarray:
    """The same constellation moved up `shift` frequency bins (wrapping within 4..511)."""
    f1 = (h["hash"] >> 15) & 511
    f2 = (h["hash"] >> 6) & 511
    dt = h["hash"] & 63
    f1 = 4 + (f1 - 4 + shift) % 508
    f2 = 4 + (f2 - 4 + shift) % 508
    out = np.zeros(len(h), HASH_DTYPE)
    out["hash"] = (f1 << 15) | (f2 << 6) | dt
    out["time"] = h["time"]
    return out


def main():
    prints, _ = read_dump(DATA / "prints.bin")
    split = json.loads((DATA / "split.json").read_text())
    paths = files()
    rng = np.random.default_rng(3)
    qtracks = rng.choice(500, 200, replace=False)
    queries = []
    for i in qtracks:
        x, r = decode(paths[split["db"][i]])
        if r <= 0 or len(x) < r * 12:
            continue
        s = int(rng.uniform(1, len(x) / r - 6) * r)
        clip = x[s : s + int(5 * r)]
        queries.append((int(i), "clean", fingerprint(clip, r)))
        queries.append((int(i), "noise 5 dB", fingerprint(degrade.add_noise(clip, 5, rng), r)))
    rows = []
    sizes = [500, 1000, 2000, 4000, 7000]
    plan = [(n, prints[:n], "real") for n in sizes]
    for copies in [2, 4, 8]:
        plan.append((7000 * copies, None, "synthetic"))
    for n, ps, kind in plan:
        if ps is None:
            copies = n // 7000
            ps = list(prints)
            for c in range(1, copies):
                ps += [shifted(h, 61 * c) for h in prints]
        t = time.perf_counter()
        ix = Index.build(ps)
        build = time.perf_counter() - t
        del ps
        times = {"clean": [], "noise 5 dB": []}
        right = {"clean": 0, "noise 5 dB": 0}
        for _ in range(2):  # the first pass warms the caches; keep the second
            for k in times:
                times[k].clear()
                right[k] = 0
            for i, cond, h in queries:
                t = time.perf_counter()
                m = ix.query_hashes(h, k=1)
                times[cond].append((time.perf_counter() - t) * 1000)
                right[cond] += bool(m) and m[0][0] == i
        nq = len(queries) // 2
        row = {"tracks": n, "kind": kind, "postings": ix.postings, "index_mb": (ix.postings * 4 + (1 << 24) * 4) / 2**20,
               "build_s": round(build, 2), "audio_hours": round(n * 30 / 3600, 1)}
        for k in times:
            row[k] = {"median_ms": float(np.median(times[k])), "p95_ms": float(np.percentile(times[k], 95)), "top1": right[k] / nq}
        rows.append(row)
        print(row, flush=True)
        del ix
    RESULTS.mkdir(exist_ok=True)
    (RESULTS / "scaling.json").write_text(json.dumps({"queries_per_condition": len(queries) // 2, "query_seconds": 5, "rows": rows}, indent=1))
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(figsize=(7, 4))
    for k, style in [("clean", "o-"), ("noise 5 dB", "s--")]:
        real = [r for r in rows if r["kind"] == "real"]
        syn = [r for r in rows if r["kind"] == "synthetic"]
        ax.plot([r["tracks"] for r in real], [r[k]["median_ms"] for r in real], style, color="C0" if k == "clean" else "C1", label=f"{k}, real")
        ax.plot([real[-1]["tracks"]] + [r["tracks"] for r in syn], [real[-1][k]["median_ms"]] + [r[k]["median_ms"] for r in syn], style,
                color="C0" if k == "clean" else "C1", alpha=0.45, label=f"{k}, synthetic copies")
    ax.set(xscale="log", yscale="log", xlabel="tracks in the index (30 s each)", ylabel="search time, median (ms)",
           title="Search time for a 5 s query (fingerprinting not included)")
    ax.grid(alpha=0.3, which="both")
    ax.legend(fontsize=8)
    fig.tight_layout()
    DOCS.mkdir(exist_ok=True)
    fig.savefig(DOCS / "scaling.png", dpi=130)


if __name__ == "__main__":
    main()
