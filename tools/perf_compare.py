#!/usr/bin/env python3
"""Compares two sets of asset_stress benchmark runs (used by ./check perf).

    perf_compare.py REFERENCE_DIR CURRENT_DIR     exit 1 if any metric got worse

Each directory holds <bench>.<run>.json files written by `asset_stress --json`, from runs that
alternated between the two builds. Each metric is the median over a bench's runs. Every metric is a time, so lower is better. A metric counts as
changed only when it moves by more than RELATIVE *and* by more than its absolute floor, so
sub-millisecond jitter doesn't flip the verdict. The single worst frames (*_max) swing by a
third between identical runs, so they are shown but never decide the verdict.
"""

import json
import statistics
import sys
from pathlib import Path

RELATIVE = 0.10

# metric name -> (how to read it from one run, absolute floor in ms; None = shown, not judged)
METRICS = {
    "load_ms": (lambda r: statistics.mean(r["level_ms"]), 25.0),
    "loading_median": (lambda r: r["loading"]["median"], 0.3),
    "loading_p99": (lambda r: r["loading"]["p99"], 0.5),
    "loading_max": (lambda r: r["loading"]["max"], None),
    "releasing_p99": (lambda r: r["releasing"]["p99"], 0.5),
    "releasing_max": (lambda r: r["releasing"]["max"], None),
    "update_p99": (lambda r: r["update"]["p99"], 0.5),
    "present_p99": (lambda r: r["present"]["p99"], 0.5),
}


def summarize(runs_dir: Path) -> dict:
    by_bench: dict[str, list[dict]] = {}
    for path in sorted(runs_dir.glob("*.json")):
        bench = path.name.split(".")[0]
        by_bench.setdefault(bench, []).append(json.loads(path.read_text()))
    if not by_bench:
        sys.exit(f"perf_compare: no runs in {runs_dir}")
    summary = {}
    for bench, runs in by_bench.items():
        if any(run["failed"] for run in runs):
            sys.exit(f"perf_compare: {bench} had a failing run; fix that first")
        summary[bench] = {name: statistics.median(read(run) for run in runs) for name, (read, _) in METRICS.items()}
        summary[bench]["runs"] = len(runs)
    return summary


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    reference = summarize(Path(sys.argv[1]))
    current = summarize(Path(sys.argv[2]))

    worse = better = 0
    for bench, metrics in current.items():
        base = reference.get(bench)
        print(f"{bench} ({metrics['runs']} runs each)")
        if base is None:
            print("  no reference runs; skipped")
            continue
        print(f"  {'metric':<16} {'reference':>9} {'current':>9} {'change':>8}")
        for name, (_, floor) in METRICS.items():
            old, new = base[name], metrics[name]
            delta = new - old
            ratio = delta / old if old > 0 else 0.0
            verdict = "same"
            if floor is None:
                verdict = "(not judged)"
            elif abs(delta) > floor and abs(ratio) > RELATIVE:
                verdict = "WORSE" if delta > 0 else "better"
            worse += verdict == "WORSE"
            better += verdict == "better"
            print(f"  {name:<16} {old:9.2f} {new:9.2f} {ratio * 100:+7.1f}%  {verdict}")
    print(f"\n{worse} worse, {better} better (more than {RELATIVE * 100:.0f}% and past each metric's floor)")
    return 1 if worse else 0


if __name__ == "__main__":
    sys.exit(main())
