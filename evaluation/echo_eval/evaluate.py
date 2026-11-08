"""Recognition rate by clip length and degradation, and false matches on tracks not indexed.

    python -m echo_eval.evaluate [--tracks 400]

For each query track, a random 10 s window is cut (3 s and 5 s queries are its beginning), then
degraded. Queries come from three groups that never mix:
* indexed tracks: is the right track found, with a score above the threshold?
* calibration tracks (not indexed): their best scores set the thresholds, the lowest score that
  at most 1% of them reach, one per query length and per mode (with or without speed search);
* unknown tracks (not indexed, not used for the threshold): how often does a track that is not
  in the database still get a "match"?

Writes results/evaluation.json, results/threshold.json and docs/recognition.png.
"""
from __future__ import annotations

import argparse
import json
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np

from . import degrade
from .engine import ROOT, Index, decode

DATA, RESULTS, DOCS = ROOT / "data", ROOT / "results", ROOT / "docs"
LENGTHS = [3, 5, 10]
SNRS = [15, 10, 5, 0, -5]
# Speed changes: a random factor per track, its size drawn from a range, its sign at random;
# random so that the speed search's grid (steps of 1%) gets no help from the test.
SPEED_RANGES = {"speed 0.5-2%": (0.005, 0.02), "speed 2-5%": (0.02, 0.05)}
FP_TARGET = 0.01


def conditions() -> list[dict]:
    c = [{"name": "clean"}]
    c += [{"name": f"noise {s} dB", "snr": s} for s in SNRS]
    c += [{"name": "mp3", "mp3": 0.9}]
    c += [{"name": n, "speed": r} for n, r in SPEED_RANGES.items()]
    c += [{"name": f"{n} + search", "speed": r, "search": True} for n, r in SPEED_RANGES.items()]
    c += [{"name": "room", "room": True}]
    return c


def files() -> dict[int, str]:
    return {int(p.stem): str(p) for p in (DATA / "fma_small").rglob("*.mp3")}


def queries_for(track: int, path: str, seed: int, conds: list[dict]) -> list[dict]:
    """All degraded clips of one track: [{cond, length, x, rate, start}]."""
    x, rate = decode(path)
    if rate <= 0 or len(x) < rate * 12:  # a few FMA files are broken or short
        return []
    rng = np.random.default_rng(seed)
    start = float(rng.uniform(0.5, len(x) / rate - 11))
    base = x[int(start * rate) : int((start + 10.6) * rate)]  # a little extra for speed-ups
    out = []
    for c in conds:
        y, kbps = base, None
        factor = None
        if "speed" in c:
            lo, hi = c["speed"]
            factor = 1 + float(rng.choice([-1, 1])) * float(rng.uniform(lo, hi))
            y = degrade.speed(y, factor)
        if "mp3" in c:
            y, kbps = degrade.mp3(y, rate, c["mp3"])
        if "snr" in c:
            y = degrade.add_noise(y, c["snr"], rng)
        if c.get("room"):
            y = degrade.room(y, rate, rng)
        for L in LENGTHS:
            out.append({"cond": c["name"], "search": bool(c.get("search")), "length": L, "x": y[: int(L * rate)], "rate": rate,
                        "start": start, "kbps": kbps, "factor": factor})
    return out


def run(ix: Index, track: int, path: str, seed: int, conds: list[dict]) -> list[dict]:
    rows = []
    for q in queries_for(track, path, seed, conds):
        t = time.perf_counter()
        m = ix.query(q["x"], q["rate"], speed_search=q["search"], k=2)
        ms = (time.perf_counter() - t) * 1000
        rows.append({"track": track, "cond": q["cond"], "search": q["search"], "length": q["length"], "start": q["start"], "kbps": q["kbps"], "factor": q["factor"],
                     "speed_found": m[0][3] if m else None,
                     "top": m[0][0] if m else -1, "score": m[0][1] if m else 0, "runner_up": m[1][1] if len(m) > 1 else 0,
                     "offset": m[0][2] if m else None, "ms": ms})
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tracks", type=int, default=400, help="indexed tracks to query")
    ap.add_argument("--unknown", type=int, default=500)
    ap.add_argument("--threads", type=int, default=12)
    ap.add_argument("--analyse-only", action="store_true", help="reuse data/eval_rows.json")
    a = ap.parse_args()
    if a.analyse_only:
        saved = json.loads((DATA / "eval_rows.json").read_text())
        analyse(saved["results"], saved["groups"], saved["seconds"])
        return
    split = json.loads((DATA / "split.json").read_text())
    paths = files()
    ix = Index.load(DATA / "index.bin")
    position = {t: i for i, t in enumerate(split["db"])}  # FMA id -> index track id
    rng = np.random.default_rng(7)
    groups = {
        "indexed": rng.choice(split["db"], a.tracks, replace=False).tolist(),
        "calibration": split["calibration"][: a.unknown],
        "unknown": split["unknown"][: a.unknown],
    }
    conds = conditions()
    results = {}
    t0 = time.time()
    with ThreadPoolExecutor(a.threads) as pool:
        for g, tracks in groups.items():
            # Indexed tracks get every condition; for tracks not in the index, the speed-search
            # conditions matter too (more tries, more chances of a false match).
            jobs = [pool.submit(run, ix, t, paths[t], 1000 + t, conds) for t in tracks]
            results[g] = [r for j in jobs for r in j.result()]
            print(f"{g}: {len(results[g])} queries, {time.time() - t0:.0f} s", flush=True)
    for r in results["indexed"]:
        r["right"] = r["top"] == position[r["track"]]
    seconds = round(time.time() - t0)
    (DATA / "eval_rows.json").write_text(json.dumps({"results": results, "groups": {g: len(v) for g, v in groups.items()}, "seconds": seconds}))
    analyse(results, {g: len(v) for g, v in groups.items()}, seconds)


def calibrate(scores: list[int]) -> int:
    """The lowest score that at most FP_TARGET of the calibration queries reach."""
    a = np.array(scores)
    return int(min(s for s in range(1, int(a.max()) + 2) if np.mean(a >= s) <= FP_TARGET))


def analyse(results: dict, groups: dict, seconds: int):
    # Thresholds from the calibration group only: one per query length and per mode (a speed
    # search makes 21 tries, so a track that is not there has more chances of a high score;
    # longer queries have more hashes, so chance agreements grow too).
    thresholds = {mode: {str(L): calibrate([r["score"] for r in results["calibration"] if r["length"] == L and r["search"] == (mode == "search")])
                         for L in LENGTHS} for mode in ["plain", "search"]}
    print("thresholds:", thresholds, flush=True)
    thr_of = lambda r: thresholds["search" if r["search"] else "plain"][str(r["length"])]
    conds = conditions()
    table = {}
    for c in conds:
        for L in LENGTHS:
            q = [r for r in results["indexed"] if r["cond"] == c["name"] and r["length"] == L]
            u = [r for r in results["unknown"] if r["cond"] == c["name"] and r["length"] == L]
            if not q:
                continue
            table[f"{c['name']}|{L}"] = {
                "condition": c["name"], "length": L, "queries": len(q),
                "threshold": thr_of(q[0]),
                "recognised": float(np.mean([r["right"] and r["score"] >= thr_of(r) for r in q])),
                "top1_any_score": float(np.mean([r["right"] for r in q])),
                "wrong_match": float(np.mean([(not r["right"]) and r["score"] >= thr_of(r) for r in q])),
                "unknown_queries": len(u),
                "false_match_unknown": float(np.mean([r["score"] >= thr_of(r) for r in u])) if u else None,
                "median_score": float(np.median([r["score"] for r in q])),
                "median_ms": float(np.median([r["ms"] for r in q])),
                "kbps": float(np.median([r["kbps"] for r in q])) if q[0]["kbps"] is not None else None,
            }
    offsets = [abs(r["offset"] - r["start"]) for r in results["indexed"] if r["right"] and r["cond"] == "clean"]
    worst = sorted(results["unknown"], key=lambda r: -r["score"])[:10]
    out = {"thresholds": thresholds, "fp_target": FP_TARGET, "groups": groups,
           "offset_error_s_clean_median": float(np.median(offsets)),
           "unknown_false_match_overall": float(np.mean([r["score"] >= thr_of(r) for r in results["unknown"]])),
           "calibration_false_match_overall": float(np.mean([r["score"] >= thr_of(r) for r in results["calibration"]])),
           "unknown_score_quantiles": {q: float(np.quantile([r["score"] for r in results["unknown"]], q)) for q in [0.5, 0.9, 0.99, 1.0]},
           "unknown_highest": [{k: r[k] for k in ["track", "cond", "length", "score", "top"]} for r in worst],
           "table": table, "seconds": seconds}
    RESULTS.mkdir(exist_ok=True)
    (RESULTS / "evaluation.json").write_text(json.dumps(out, indent=1))
    (RESULTS / "threshold.json").write_text(json.dumps({"lengths": LENGTHS, **thresholds, "fp_target": FP_TARGET,
                                                         "source": "echo_eval.evaluate, calibration tracks (not indexed, not used for testing)"}, indent=1))
    for k, v in table.items():
        print(f"{v['condition']:24} {v['length']:>2} s  recognised {v['recognised']:.3f}  top1 {v['top1_any_score']:.3f}  "
              f"false(unknown) {v['false_match_unknown']}  median {v['median_ms']:.1f} ms")
    figure(out)


def figure(out: dict):
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    DOCS.mkdir(exist_ok=True)
    t = out["table"]
    fig, ax = plt.subplots(1, 2, figsize=(11, 4))
    xs = ["clean"] + [f"noise {s} dB" for s in SNRS]
    for L in LENGTHS:
        ax[0].plot(["clean"] + [str(s) for s in SNRS], [t[f"{c}|{L}"]["recognised"] for c in xs], "o-", label=f"{L} s")
    ax[0].set(xlabel="SNR (dB, pink noise)", ylabel="recognised", ylim=(0, 1.02), title="Recognition against noise")
    ax[0].legend(title="query")
    ax[0].grid(alpha=0.3)
    others = ["clean", "mp3", "room"] + list(SPEED_RANGES) + [f"{n} + search" for n in SPEED_RANGES]
    w = 0.27
    for j, L in enumerate(LENGTHS):
        ax[1].bar(np.arange(len(others)) + (j - 1) * w, [t[f"{c}|{L}"]["recognised"] for c in others], w, label=f"{L} s")
    ax[1].set_xticks(np.arange(len(others)), [c.replace(" + search", "\n+search") for c in others], fontsize=7, rotation=45, ha="right")
    ax[1].set(ylim=(0, 1.02), title="Other degradations")
    ax[1].grid(axis="y", alpha=0.3)
    ax[1].legend(title="query", fontsize=8)
    fig.tight_layout()
    fig.savefig(DOCS / "recognition.png", dpi=130)
    plt.close(fig)


if __name__ == "__main__":
    main()
