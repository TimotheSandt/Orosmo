#!/usr/bin/env python3
"""Coût GPU par passe des effets de M10 (M10 L9) : la scène `--scene lighting` de la démo, avec chaque effet puis sans lui.

    lighting_costs.py [--bin apps/demo/bin/release/<PROJECT_NAME>] [--api vulkan,opengl] [--runs 3] [--frames 240]
                      [--size 1280x720] [--baked] [--out FICHIER.json]

Binaire par défaut : celui de `make all-release` (ou `make demo-release`), `apps/demo/bin/release/<PROJECT_NAME>`, le nom étant
lu comme le Makefile de la démo le lit (`apps/demo/config.mk`, puis `apps/demo/config.local.mk`, ignoré par git, qui le
remplace ; l'environnement l'emporte sur un `?=`). `--bin` choisit un autre binaire.

Pour chaque backend et chaque configuration (tout allumé, puis un effet éteint à la fois ; avec `--baked`, l'éclairage précalculé
à la place des sondes, cuit une fois avant par `--bake-lighting`), la démo tourne `runs` fois sans fenêtre, `--gpu-timings on`, et
écrit le temps GPU de chaque passe du graphe sur la seconde moitié des images, médiane et 10e centile
(`Perf: pass <nom> gpuMedianMs=<ms> gpuLowMs=<ms>`, apps/demo/src/Scene/lighting_scene.cpp). Une exécution dont les passes
sont mesurées sur le CPU (`Perf: pass timers source=cpu` : périphérique sans horodatages) est refusée : le rapport ne compare
que des temps GPU. Les exécutions sont entrelacées
(une de chaque configuration, puis on recommence) ; le script garde la médiane des exécutions et écrit, pour le 10e centile
puis pour la médiane, deux tableaux Markdown par backend : les passes avec tous les effets, puis, par effet, ce qu'il coûte
(total des passes avec lui moins sans lui, et la part de la passe de scène). `--out` garde aussi chaque exécution (`runs`). Sur un GPU partagé, les autres travaux ne font
qu'allonger des images : le 10e centile approche le coût au repos, la médiane le coût vécu. Valeurs indicatives, répéter
(`--runs`). Utiliser un binaire RELEASE (validation coupée).
"""
import argparse
import json
import os
import re
import shutil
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
PROJECT_NAME = re.compile(r"\s*(?:export\s+)?PROJECT_NAME\s*(\?=|::=|:=|=)\s*(.*?)\s*(?:#.*)?$")
CONDITIONAL = re.compile(r"\s*(ifeq|ifneq|ifdef|ifndef|else|endif)\b")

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


def make_project_name(root=ROOT, environ=None):
    """`PROJECT_NAME` tel que make l'évalue dans `apps/demo` (conditions et variables comprises) ; None sans make, sans Makefile
    ou si make échoue."""
    environ = os.environ if environ is None else environ
    demo = Path(root) / "apps" / "demo"
    if not (demo / "Makefile").is_file() or shutil.which("make") is None:
        return None
    try:
        # BUILD_TYPE=release : le nom que donne `make all-release` (un nom qui en dépend suit la release, pas l'environnement).
        # Passée en argument, elle l'emporte aussi sur un `BUILD_TYPE :=` de config*.mk, comme le but `release` de
        # apps/demo/Makefile (`BUILD_TYPE := release` quand le but contient « release »).
        # `--eval` demande GNU make 3.82 ou plus : un make plus ancien échoue, et la lecture des fichiers prend le relais.
        proc = subprocess.run(["make", "-s", "--no-print-directory", "-C", str(demo), "BUILD_TYPE=release", "--eval",
                               "__orosmo_project_name: ; @echo $(PROJECT_NAME)", "__orosmo_project_name"],
                              capture_output=True, text=True, errors="replace", timeout=60, env=dict(environ))
    except (OSError, subprocess.SubprocessError):
        return None
    lines = proc.stdout.strip().splitlines()
    return lines[-1].strip() if proc.returncode == 0 and lines and lines[-1].strip() else None


def project_name(root=ROOT, environ=None):
    """Nom de l'exécutable release de la démo. D'abord demandé à make (`make_project_name`) ; sans make, lu comme son Makefile le
    lit : `config.mk` puis `config.local.mk` (inclus après) ; `:=` et `=` remplacent, `?=` ne pose le nom que s'il ne l'est pas
    encore (l'environnement compte comme déjà posé) ; `export` accepté, guillemets retirés. Une valeur qui référence une variable
    de make, ou posée dans une condition (`ifeq`…`endif`), n'est pas évaluée : ignorée avec un avertissement sur stderr."""
    environ = os.environ if environ is None else environ
    evaluated = make_project_name(root, environ)
    if evaluated is not None:
        return evaluated
    name = environ.get("PROJECT_NAME") or None
    for config in ("config.mk", "config.local.mk"):
        path = Path(root) / "apps" / "demo" / config
        if not path.is_file():
            continue
        depth = 0
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            conditional = CONDITIONAL.match(line)
            if conditional:
                word = conditional.group(1)
                # `else` et `else ifeq …` restent dans la même condition (un seul `endif`) : profondeur inchangée.
                depth += 1 if word.startswith("if") else -1 if word == "endif" else 0
                depth = max(depth, 0)
                continue
            match = PROJECT_NAME.match(line)
            if not match or (match.group(1) == "?=" and name is not None):
                continue
            if depth > 0 or "$" in match.group(2):
                why = "posé dans une condition de make" if depth > 0 else f"calculé par make ({match.group(2)})"
                print(f"lighting_costs : {path} : PROJECT_NAME {why}, non évalué sans make ; "
                      "binaire par défaut peut-être faux, passer --bin", file=sys.stderr)
                continue
            name = match.group(2).strip("\"'")
    return name or "Orosmo"


def default_binary(root=ROOT, environ=None):
    """Binaire release de la démo produit par `make all-release` : `apps/demo/bin/release/<PROJECT_NAME>[.exe]`."""
    return Path(root) / "apps" / "demo" / "bin" / "release" / (project_name(root, environ) + (".exe" if os.name == "nt" else ""))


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
                        help="binaire release de la démo (défaut : apps/demo/bin/release/<PROJECT_NAME> de apps/demo/config*.mk)")
    parser.add_argument("--api", default="vulkan,opengl")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--frames", type=int, default=240)
    parser.add_argument("--size", default="1280x720")
    parser.add_argument("--baked", action="store_true", help="ajoute l'éclairage précalculé (cuit une fois avant)")
    parser.add_argument("--out")
    args = parser.parse_args(argv)
    if args.bin is None:  # make n'est demandé qu'ici : ni pour --help ni quand --bin est donné
        args.bin = str(default_binary())
    if not Path(args.bin).is_file():
        parser.error(f"binaire introuvable : {args.bin} (construire d'abord avec `make all-release`, ou donner --bin)")
    try:
        return measure(args)
    except RuntimeError as error:
        print(error, file=sys.stderr)
        return 1


def measure(args):
    configs = CONFIGS + ([BAKED] if args.baked else [])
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
            print(markdown(api, results, label))
    if args.out:
        Path(args.out).write_text(json.dumps(
            {a: {st: (r if st == "runs" else {n: {"passes": p, "total": t} for n, (p, t) in r.items()}) for st, r in by.items()}
             for a, by in report.items()},
            indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
