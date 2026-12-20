#!/usr/bin/env python3
"""Riepilogo del log delle durate di Lesto (JSON Lines).

Uso: python3 tools/summarize_timings.py [~/.cache/lesto/timings.jsonl]
Stampa mediana, p95 e massimo per ogni tipo di misura.
"""
import json
import math
import os
import sys
from collections import defaultdict
from statistics import median


def p95(values):
    s = sorted(values)
    return s[max(0, math.ceil(0.95 * len(s)) - 1)]


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser("~/.cache/lesto/timings.jsonl")
    groups = defaultdict(list)
    counts = defaultdict(int)
    with open(path, encoding="utf-8") as f:
        for line in f:
            try:
                e = json.loads(line)
            except json.JSONDecodeError:
                continue
            kind = e.get("kind")
            counts[kind] += 1
            if kind in ("keystroke", "completion"):
                tag = e.get("tag") or "-"
                groups[f"{kind} [{tag}]"].append(e["ms"])
            elif kind == "visible" and e.get("total_ms", -1) >= 0:
                groups["anteprima: ultimo tasto → pagina visibile"].append(e["total_ms"])
            elif kind == "compile":
                t = e.get("type")
                for k in ("sync_ms", "compile_ms", "post_ms", "ready_ms"):
                    groups[f"compilazione {t}: {k}"].append(e[k])
    print(f"{'misura':55} {'n':>5} {'mediana':>9} {'p95':>9} {'max':>9}")
    for name in sorted(groups):
        v = groups[name]
        print(f"{name:55} {len(v):5d} {median(v):9.1f} {p95(v):9.1f} {max(v):9.1f}")
    other = {k: n for k, n in counts.items() if k in ("discarded", "superseded", "aborted")}
    if other:
        print("\neventi:", ", ".join(f"{k}={n}" for k, n in sorted(other.items())))


if __name__ == "__main__":
    main()
