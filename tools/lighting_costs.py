#!/usr/bin/env python3
"""Coût GPU par passe des effets de M10 (M10 L9) : la scène `--scene lighting` de la démo, avec chaque effet puis sans lui.

    lighting_costs.py [--bin apps/demo/bin/release/Orosmo] [--api vulkan,opengl] [--runs 3] [--frames 240] [--size 1280x720]
                      [--baked] [--out FICHIER.json]

Pour chaque backend et chaque configuration (tout allumé, puis un effet éteint à la fois ; avec `--baked`, l'éclairage précalculé
à la place des sondes, cuit une fois avant par `--bake-lighting`), la démo tourne `runs` fois sans fenêtre, `--gpu-timings on`, et
écrit le temps GPU médian de chaque passe du graphe sur la seconde moitié des images (`Perf: pass <nom> gpuMedianMs=<ms>`,
apps/demo/src/Scene/lighting_scene.cpp). Le script garde la médiane des exécutions et écrit deux tableaux Markdown par backend :
les passes avec tous les effets, puis, par effet, ce qu'il coûte (total des passes avec lui moins sans lui, et la part de la passe
de scène). GPU partagé ou chargé : valeurs indicatives, répéter (`--runs`). Utiliser un binaire RELEASE (validation coupée).
"""
import argparse
import json
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PASS = re.compile(r"Perf: pass (\S+) gpuMedianMs=([0-9.eE+-]+)")
TOTAL = re.compile(r"Perf: passes total gpuMedianMs=([0-9.eE+-]+)")

# (nom affiché, options de la démo) ; la première est la référence (tout allumé).
CONFIGS = [
    ("all", []),
    ("point-shadows", ["--point-shadows", "off"]),
    ("area-lights", ["--area-lights", "off"]),
    ("ssr", ["--ssr", "off"]),
    ("soft-shadows", ["--soft-shadows", "off"]),
    ("emissive-lighting", ["--emissive-lighting", "off"]),
    ("gi", ["--gi", "off"]),
    ("dedicated-shadows", ["--dedicated-shadows", "off"]),
]
BAKED = ("baked-lighting", ["--baked-lighting", "on", "--gi", "off"])


def parse_passes(log):
    """Temps de chaque passe (ordre d'exécution) et total, lus dans la sortie d'une exécution."""
    passes = {name: float(value) for name, value in PASS.findall(log)}
    total = TOTAL.search(log)
    return passes, (float(total.group(1)) if total else sum(passes.values()))


def run_once(binary, api, frames, size, extra):
    with tempfile.TemporaryDirectory() as scratch:
        cmd = [str(binary), "--scene", "lighting", "--api", api, "--strict-backend", "--headless", "--gpu-timings", "on",
               "--size", size, "--capture", scratch, "--capture-frames", str(frames)] + list(extra)
        proc = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=900)
    log = proc.stdout + proc.stderr
    if proc.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} : code {proc.returncode}\n{log[-1500:]}")
    return parse_passes(log)


def bake(binary, api):
    cmd = [str(binary), "--scene", "lighting", "--api", api, "--strict-backend", "--headless", "--bake-lighting"]
    proc = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=1800)
    if proc.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} : code {proc.returncode}\n{(proc.stdout + proc.stderr)[-1500:]}")


def median_runs(runs):
    """Médiane, passe par passe, de plusieurs exécutions ; une passe absente d'une exécution n'y compte pas."""
    names = []
    for passes, _ in runs:
        names += [n for n in passes if n not in names]
    passes = {n: statistics.median([p[n] for p, _ in runs if n in p]) for n in names}
    return passes, statistics.median([t for _, t in runs])


def effect_rows(results):
    """Par effet : coût = total avec tous les effets moins total sans lui ; passes qu'il ajoute ; écart de la passe de scène."""
    reference, total = results["all"]
    rows = []
    for name, (passes, without_total) in results.items():
        if name == "all":
            continue
        if name == BAKED[0]:
            # Précalculé contre sondes en temps réel : coût = total avec le fichier lu moins total avec les sondes.
            delta_total = without_total - total
            added = sorted(n for n in passes if n not in reference)
            removed = sorted(n for n in reference if n not in passes)
            rows.append((name, delta_total, passes.get("scene", 0.0) - reference.get("scene", 0.0), added, removed))
            continue
        added = sorted(n for n in reference if n not in passes)
        rows.append((name, total - without_total, reference.get("scene", 0.0) - passes.get("scene", 0.0), added, []))
    return rows


def markdown(api, results):
    reference, total = results["all"]
    out = [f"### {api}", "", "| Passe (tout allumé) | GPU (ms) |", "|---|---:|"]
    out += [f"| `{n}` | {v:.3f} |" for n, v in reference.items()]
    out += [f"| **total** | **{total:.3f}** |", "", "| Effet | Coût total (ms) | Dont passe `scene` (ms) | Passes propres |", "|---|---:|---:|---|"]
    for name, delta, scene, added, removed in effect_rows(results):
        own = ", ".join(f"`{n}` {reference.get(n, results[name][0].get(n, 0.0)):.3f}" for n in added) or "—"
        if removed:
            own += " ; sans " + ", ".join(f"`{n}`" for n in removed)
        out.append(f"| {name} | {delta:+.3f} | {scene:+.3f} | {own} |")
    return "\n".join(out) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bin", default=str(ROOT / "apps/demo/bin/release/Orosmo"))
    parser.add_argument("--api", default="vulkan,opengl")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--frames", type=int, default=240)
    parser.add_argument("--size", default="1280x720")
    parser.add_argument("--baked", action="store_true", help="ajoute l'éclairage précalculé (cuit une fois avant)")
    parser.add_argument("--out")
    args = parser.parse_args(argv)
    configs = CONFIGS + ([BAKED] if args.baked else [])
    report = {}
    for api in args.api.split(","):
        if args.baked:
            bake(args.bin, api)
        results = {}
        for name, extra in configs:
            runs = [run_once(args.bin, api, args.frames, args.size, extra) for _ in range(args.runs)]
            results[name] = median_runs(runs)
            print(f"{api} {name}: total {results[name][1]:.3f} ms", file=sys.stderr)
        report[api] = results
        print(markdown(api, results))
    if args.out:
        Path(args.out).write_text(json.dumps({a: {n: {"passes": p, "total": t} for n, (p, t) in r.items()} for a, r in report.items()}, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
