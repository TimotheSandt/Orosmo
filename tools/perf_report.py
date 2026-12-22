#!/usr/bin/env python3
"""Tableaux Markdown des rapports de performance de la démo (M10 bis L15, `--perf-report`).

    perf_report.py RAPPORT.json [RAPPORT.json ...] [--passes] [--top N]

Chaque rapport (JSON, `renderer::PerfReport`, écrit par `apps/demo/bin/<type>/<PROJECT_NAME> --perf-report FICHIER`) donne une
ligne du tableau principal : scène, API, résolution, image (médiane et 95e centile), travail du processeur, somme des passes sur le
GPU, dessins par image et mémoire comptée par le RHI (total à la fin, et son pic depuis la création du périphérique, `peakTotalBytes`,
M10 bis L20 ; « — » pour un rapport plus ancien qui ne l'a pas). Plusieurs rapports d'une même configuration (même scène, même API, mêmes
options, même GPU et même pilote, même mode avec ou sans fenêtre et vsync) sont réunis : la médiane de leurs médianes. `--passes` ajoute, par rapport, le tableau des passes (temps CPU et GPU,
médiane et 95e centile), les `--top` plus chères sur le GPU (toutes par défaut). Utilisé pour écrire `docs/PERF_BUDGETS.md`.
"""
import argparse
import json
import statistics
import sys
from pathlib import Path

MIB = 1024.0 * 1024.0


def load(path):
    """Rapport lu et vérifié (format et version) ; ValueError sinon."""
    with open(path, encoding="utf-8") as stream:
        report = json.load(stream)
    if not isinstance(report, dict) or report.get("format") != "orosmo-perf-report" or report.get("version") != 1:
        raise ValueError(f"{path}: not an orosmo-perf-report version 1")
    return report


def key(report):
    """Configuration d'un rapport : ce qui ne se mesure pas."""
    options = tuple(sorted(report.get("options", {}).items()))
    resolution = report["resolution"]
    return (report["scene"], report["api"], resolution["width"], resolution["height"], report.get("headless"),
            report.get("vsync"), report.get("device"), report.get("driver"), options)


def category_mib(report, name):
    for category in report["memory"]["categories"]:
        if category["name"] == name:
            return category["bytes"] / MIB
    return 0.0


def labels(configurations):
    """Nom de chaque configuration ({clé: rapports} → {clé: nom}) : la scène, suivie des options qui la distinguent des autres
    configurations de la même scène, par exemple « default (ui=hud) » et « default (ui=off) » (M10 bis L21 : sans cela, la cour
    avec et sans HUD donnait deux lignes « default » indiscernables dans le résumé de la CI)."""
    by_scene = {}
    for config, reports in configurations.items():
        by_scene.setdefault(reports[0]["scene"], []).append(config)
    names = {}
    for scene, configs in by_scene.items():
        options = [dict(config[-1]) for config in configs]  # options : dernier élément de la clé (`key`)
        differing = sorted({name for o in options for name in o if any(other.get(name) != o.get(name) for other in options)})
        for config, o in zip(configs, options):
            extra = ", ".join(f"{name}={o.get(name, '—')}" for name in differing)
            names[config] = f"{scene} ({extra})" if extra else scene
    return names


def summary(reports, label=None):
    """Une ligne (dictionnaire) pour des rapports d'une même configuration : médiane des valeurs de chaque rapport. `label`
    remplace le nom de la scène (voir `labels`)."""
    first = reports[0]

    def med(values):
        values = [v for v in values if v is not None]
        return statistics.median(values) if values else None

    gpu = [r["passesTotal"]["gpuMedianMs"] for r in reports]
    return {
        "scene": label or first["scene"],
        "api": first["api"],
        "resolution": f'{first["resolution"]["width"]}x{first["resolution"]["height"]}',
        "runs": len(reports),
        "frame": med([r["frameMs"]["median"] for r in reports]),
        "frame95": med([r["frameMs"]["p95"] for r in reports]),
        "cpu": med([r["cpuWorkMs"]["median"] for r in reports]),
        "gpu": med(gpu),
        "draws": med([r["drawCalls"]["median"] for r in reports]),
        "memory": med([r["memory"]["totalBytes"] / MIB for r in reports]),
        "peak": med([r["memory"]["peakTotalBytes"] / MIB if "peakTotalBytes" in r["memory"] else None for r in reports]),
        "targets": med([category_mib(r, "renderTarget") for r in reports]),
    }


def fmt(value, digits=2):
    return "—" if value is None else f"{value:.{digits}f}"


def main_table(rows):
    lines = ["| Scène | API | Résolution | Image médiane (ms) | Image p95 (ms) | Travail CPU (ms) | Passes GPU (ms) | Dessins | Mémoire (Mio) | Pic (Mio) | dont cibles (Mio) | Exécutions |",
             "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    for row in rows:
        lines.append(f'| {row["scene"]} | {row["api"]} | {row["resolution"]} | {fmt(row["frame"])} | {fmt(row["frame95"])} | {fmt(row["cpu"])} | '
                     f'{fmt(row["gpu"])} | {fmt(row["draws"], 0)} | {fmt(row["memory"], 1)} | {fmt(row["peak"], 1)} | {fmt(row["targets"], 1)} | {row["runs"]} |')
    return "\n".join(lines)


def passes_table(report, top=None, label=None):
    passes = list(report["passes"])
    if report["gpuTimers"]:
        passes.sort(key=lambda p: -(p["gpuMs"] or {}).get("median", 0.0))
    if top:
        passes = passes[:top]
    lines = [f'{label or report["scene"]} · {report["api"]} · {report["resolution"]["width"]}x{report["resolution"]["height"]}', "",
             "| Passe | GPU médiane (ms) | GPU p95 (ms) | CPU médiane (ms) | CPU p95 (ms) |", "| --- | --- | --- | --- | --- |"]
    for p in passes:
        gpu = p["gpuMs"] or {}
        lines.append(f'| {p["name"]} | {fmt(gpu.get("median"), 3)} | {fmt(gpu.get("p95"), 3)} | {fmt(p["cpuMs"]["median"], 3)} | {fmt(p["cpuMs"]["p95"], 3)} |')
    return "\n".join(lines)


def positive(text):
    """Entier strictement positif (`--top`)."""
    value = int(text)
    if value <= 0:
        raise argparse.ArgumentTypeError(f"{text}: expected a positive integer")
    return value


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("reports", nargs="+", type=Path)
    parser.add_argument("--passes", action="store_true", help="tableau des passes de chaque configuration")
    parser.add_argument("--top", type=positive, default=None, help="seulement les N passes les plus chères sur le GPU")
    args = parser.parse_args(argv)
    groups = {}
    try:
        for path in args.reports:
            report = load(path)
            groups.setdefault(key(report), []).append(report)
    except (OSError, ValueError, KeyError) as error:
        print(f"perf_report.py: {error}", file=sys.stderr)
        return 1
    names = labels(groups)
    print(main_table([summary(reports, names[config]) for config, reports in groups.items()]))
    if args.passes:
        for config, reports in groups.items():
            print()
            print(passes_table(reports[0], args.top, names[config]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
