#!/usr/bin/env python3
"""Coût GPU par passe des effets de M10 (M10 L9) : la scène `--scene lighting` de la démo, avec chaque effet puis sans lui.

    lighting_costs.py [--bin apps/demo/bin/release/Orosmo] [--api vulkan,opengl] [--runs 3] [--frames 240]
                      [--size 1280x720] [--baked | --isolated] [--out FICHIER.json]

Binaire par défaut : celui de `make all-release` (ou `make demo-release`), `apps/demo/bin/release/Orosmo` : le Makefile racine
donne ce nom à la démo (`DEMO_NAME`, passé en `PROJECT_NAME` ; `apps/demo/config.mk` reste le modèle d'`orosmo init`, A158).
`--bin` choisit un autre binaire.

Pour chaque backend et chaque configuration (tout allumé, puis un effet éteint à la fois ; avec `--baked`, l'éclairage précalculé
à la place des sondes, cuit une fois avant par `--bake-lighting`), la démo tourne `runs` fois sans fenêtre, `--gpu-timings on`, et
écrit le temps GPU de chaque passe du graphe sur la seconde moitié des images, médiane et 10e centile
(`Perf: pass <nom> gpuMedianMs=<ms> gpuLowMs=<ms>`, apps/demo/src/scene/lighting_scene.cpp). Une exécution dont les passes
sont mesurées sur le CPU (`Perf: pass timers source=cpu` : périphérique sans horodatages) est refusée : le rapport ne compare
que des temps GPU. Les exécutions sont entrelacées
(une de chaque configuration, puis on recommence) ; le script garde la médiane des exécutions et écrit, pour le 10e centile
puis pour la médiane, deux tableaux Markdown par backend : les passes avec tous les effets, puis, par effet, ce qu'il coûte
(total des passes avec lui moins sans lui, et la part de la passe de scène). `--out` garde aussi chaque exécution (`runs`). Sur un GPU partagé, les autres travaux ne font
qu'allonger des images : le 10e centile approche le coût au repos, la médiane le coût vécu. Valeurs indicatives, répéter
(`--runs`). Utiliser un binaire RELEASE (validation coupée).

`--isolated` : l'inverse, chaque effet SEUL (tout le reste éteint, boule de verre comprise). Un tableau par backend et par
statistique : total, ce que l'effet ajoute à la scène sans aucun effet, et les passes où il l'ajoute.
"""
import argparse
import json
import os
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NUMBER = r"([0-9.eE+-]+)"
PASS = re.compile(r"Perf: pass (\S+) gpuMedianMs=" + NUMBER + r"(?: gpuLowMs=" + NUMBER + r")?")
TOTAL = re.compile(r"Perf: passes total gpuMedianMs=" + NUMBER + r"(?: gpuLowMs=" + NUMBER + r")?")
STATISTICS = (("low", "10e centile des images"), ("median", "médiane des images"))
SOURCE = re.compile(r"Perf: pass timers source=(\w+)")
CPU_PASS = re.compile(r"Perf: pass \S+ cpuMedianMs=")
# Nom du binaire release de la démo : `DEMO_NAME` du Makefile racine (tests/tools/test_lighting_costs.py vérifie qu'ils restent
# les mêmes).
DEMO_NAME = "Orosmo"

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
# `--isolated` : effets allumés un par un (`glass` : la boule de verre, donc la transparence).
EFFECTS = [name for name, _ in CONFIGS if name != "all"] + ["glass"]
BAKED = ("baked-lighting", ["--baked-lighting", "on", "--gi", "off"])


def isolated_configs():
    """Aucun effet, puis chaque effet seul, puis tous."""
    def options(on):
        return [word for effect in EFFECTS for word in ("--" + effect, "on" if effect in on else "off")]
    return [("none", options([]))] + [(effect, options([effect])) for effect in EFFECTS] + [("all", options(EFFECTS))]


def isolated_markdown(api, results, label):
    base, base_total = results["none"]
    out = [f"### {api}, {label}, chaque effet seul", "", "| Effet seul | Total (ms) | Ajouté (ms) | Où |", "|---|---:|---:|---|",
           f"| aucun | {base_total:.2f} | | `scene` {base.get('scene', 0.0):.2f} |"]
    for name, (passes, total) in results.items():
        if name == "none":
            continue
        deltas = sorted(((passes[n] - base.get(n, 0.0), n) for n in passes), reverse=True)
        where = ", ".join(f"`{n}` {d:+.2f}" for d, n in deltas[:4] if d >= 0.05) or "—"
        out.append(f"| {'tous' if name == 'all' else name} | {total:.2f} | {total - base_total:+.2f} | {where} |")
    return "\n".join(out) + "\n"


def parse_passes(log, statistic="median"):
    """Temps de chaque passe (ordre d'exécution) et total, lus dans la sortie d'une exécution : médiane (`median`) ou 10e
    centile (`low` ; une sortie sans `gpuLowMs` donne la médiane)."""
    passes = {}
    for name, median, low in PASS.findall(log):
        passes[name] = float(low) if statistic == "low" and low else float(median)
    total = TOTAL.search(log)
    if not total:
        return passes, sum(passes.values())
    value = total.group(2) if statistic == "low" and total.group(2) else total.group(1)
    return passes, float(value)


def default_binary(root=ROOT):
    """Binaire release de la démo produit par `make all-release` : `apps/demo/bin/release/Orosmo[.exe]`."""
    return Path(root) / "apps" / "demo" / "bin" / "release" / (DEMO_NAME + (".exe" if os.name == "nt" else ""))


def timer_source(log):
    """Source des temps des passes d'une sortie : `gpu`, `cpu`, ou None (sortie sans passes ni ligne de source)."""
    match = SOURCE.search(log)
    if match:
        return match.group(1)
    if CPU_PASS.search(log) or "Perf: GPU timers unavailable" in log:
        return "cpu"
    return "gpu" if PASS.search(log) else None


def require_gpu_times(log, what):
    """Refuse une sortie dont les passes sont mesurées ailleurs que sur le GPU (repli CPU sans horodatages)."""
    source = timer_source(log)
    if source != "gpu":
        found = "aucun temps de passe" if source is None else f"temps de passes mesurés sur le {source.upper()}"
        raise RuntimeError(f"{what} : {found} (minuteries GPU absentes : `Capabilities::timestampQueries`, ou "
                           "`--gpu-timings on` manquant) ; refusé, ce rapport ne compare que des temps GPU")
    if not PASS.search(log):
        raise RuntimeError(f"{what} : aucune passe mesurée (trop peu d'images : augmenter --frames) ; refusé plutôt qu'un coût nul")


def run_once(binary, api, frames, size, extra):
    with tempfile.TemporaryDirectory() as scratch:
        cmd = [str(binary), "--scene", "lighting", "--api", api, "--strict-backend", "--headless", "--gpu-timings", "on",
               "--size", size, "--capture", scratch, "--capture-frames", str(frames)] + list(extra)
        proc = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=900)
    log = proc.stdout + proc.stderr
    if proc.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} : code {proc.returncode}\n{log[-1500:]}")
    require_gpu_times(log, " ".join(cmd))
    return {statistic: parse_passes(log, statistic) for statistic, _ in STATISTICS}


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


def markdown(api, results, label="médiane des images"):
    reference, total = results["all"]
    out = [f"### {api}, {label}", "", "| Passe (tout allumé) | GPU (ms) |", "|---|---:|"]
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
    parser.add_argument("--bin", default=None,
                        help="binaire release de la démo (défaut : apps/demo/bin/release/Orosmo)")
    parser.add_argument("--api", default="vulkan,opengl")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--frames", type=int, default=240)
    parser.add_argument("--size", default="1280x720")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--baked", action="store_true", help="ajoute l'éclairage précalculé (cuit une fois avant)")
    mode.add_argument("--isolated", action="store_true", help="chaque effet seul, au lieu de tout sauf lui")
    parser.add_argument("--out")
    args = parser.parse_args(argv)
    if args.bin is None:
        args.bin = str(default_binary())
    if not Path(args.bin).is_file():
        parser.error(f"binaire introuvable : {args.bin} (construire d'abord avec `make all-release`, ou donner --bin)")
    try:
        return measure(args)
    except RuntimeError as error:
        print(error, file=sys.stderr)
        return 1


def measure(args):
    configs = isolated_configs() if args.isolated else CONFIGS + ([BAKED] if args.baked else [])
    report = {}
    for api in args.api.split(","):
        if args.baked:
            bake(args.bin, api)
        runs = {name: [] for name, _ in configs}
        for attempt in range(args.runs):  # entrelacées : une charge passagère touche toutes les configurations
            for name, extra in configs:
                runs[name].append(run_once(args.bin, api, args.frames, args.size, extra))
                print(f"{api} {name} #{attempt + 1}: total {runs[name][-1]['low'][1]:.3f} ms (10e centile), "
                      f"{runs[name][-1]['median'][1]:.3f} ms (médiane)", file=sys.stderr)
        report[api] = {"runs": {name: [{st: {"passes": r[st][0], "total": r[st][1]} for st, _ in STATISTICS} for r in runs[name]]
                                for name, _ in configs}}
        for statistic, label in STATISTICS:
            results = {name: median_runs([r[statistic] for r in runs[name]]) for name, _ in configs}
            report[api][statistic] = results
            print((isolated_markdown if args.isolated else markdown)(api, results, label))
    if args.out:
        Path(args.out).write_text(json.dumps(
            {a: {st: (r if st == "runs" else {n: {"passes": p, "total": t} for n, (p, t) in r.items()}) for st, r in by.items()}
             for a, by in report.items()},
            indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
