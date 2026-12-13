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


def summary(reports):
    """Une ligne (dictionnaire) pour des rapports d'une même configuration : médiane des valeurs de chaque rapport."""
    first = reports[0]

    def med(values):
        values = [v for v in values if v is not None]
        return statistics.median(values) if values else None

    gpu = [r["passesTotal"]["gpuMedianMs"] for r in reports]
    return {
        "scene": first["scene"],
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


def passes_table(report, top=None):
    passes = list(report["passes"])
    if report["gpuTimers"]:
        passes.sort(key=lambda p: -(p["gpuMs"] or {}).get("median", 0.0))
    if top:
        passes = passes[:top]
    lines = [f'{report["scene"]} · {report["api"]} · {report["resolution"]["width"]}x{report["resolution"]["height"]}', "",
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
    print(main_table([summary(reports) for reports in groups.values()]))
    if args.passes:
        for reports in groups.values():
            print()
            print(passes_table(reports[0], args.top))
    return 0


if __name__ == "__main__":
    sys.exit(main())
