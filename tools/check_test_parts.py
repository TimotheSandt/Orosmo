#!/usr/bin/env python3
"""Vérifie que les parties de tests de la CI couvrent chaque cas doctest exactement une fois.

La CI lance `make demo-test` en plusieurs parties parallèles (`.github/test-parts.json` : filtres doctest
`--test-suite`, `--test-case`, et leurs `-exclude`). Ce contrôle liste les cas de l'exécutable des tests (`--list-test-cases`)
sans filtre, puis avec les filtres de chaque partie, et compare les multiensembles de noms : un cas qu'aucune partie ne prend
(nouvelle suite oubliée) ou que deux parties prennent fait échouer le contrôle.

Usage : python3 tools/check_test_parts.py --tests apps/demo/bin/tests/tests [--parts .github/test-parts.json]
(lancé depuis la racine du dépôt ; l'exécutable est lancé dans son dossier de démo, comme `make demo-test`).
"""

from __future__ import annotations

import argparse
import collections
import json
import shlex
import subprocess
import sys
from pathlib import Path


def parse_listing(output: str) -> list[str]:
    """Noms des cas de la sortie de `--list-test-cases` : les lignes entre le titre « listing all test case names » et la
    ligne de `=` qui précède le compte final."""
    names: list[str] = []
    state = "before"
    for line in output.splitlines():
        if state == "before":
            if line.startswith("[doctest] listing all test case names"):
                state = "title"
        elif state == "title":
            if line.startswith("====="):
                state = "names"
        elif line.startswith("====="):
            break
        elif line.strip():
            names.append(line.rstrip())
    return names


def list_cases(tests: Path, args: list[str], cwd: Path) -> list[str]:
    proc = subprocess.run([str(tests.resolve()), "--list-test-cases", "--no-version=true", *args], cwd=cwd,
                          capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        sys.exit(f"check_test_parts: {tests} {' '.join(args)} failed ({proc.returncode}):\n{proc.stderr}")
    return parse_listing(proc.stdout)


def check(all_cases: list[str], parts: dict[str, list[str]]) -> list[str]:
    """Écarts entre l'union des parties et la liste complète (vide si chaque cas est pris exactement une fois)."""
    expected = collections.Counter(all_cases)
    got: collections.Counter[str] = collections.Counter()
    for cases in parts.values():
        got.update(cases)
    errors = []
    for name in sorted(expected - got):
        errors.append(f"not run by any part: {name}")
    for name in sorted(got - expected):
        owners = [part for part, cases in parts.items() if name in cases]
        errors.append(f"run by more than one part ({', '.join(owners)}): {name}")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tests", type=Path, required=True, help="exécutable des tests (apps/demo/bin/tests/tests)")
    parser.add_argument("--parts", type=Path, default=Path(".github/test-parts.json"))
    parser.add_argument("--cwd", type=Path, default=Path("apps/demo"), help="dossier de lancement (celui de make demo-test)")
    options = parser.parse_args()

    parts_spec = json.loads(options.parts.read_text(encoding="utf-8"))
    all_cases = list_cases(options.tests, [], options.cwd)
    if not all_cases:
        sys.exit("check_test_parts: no test case listed")
    parts = {spec["part"]: list_cases(options.tests, shlex.split(spec["args"]), options.cwd) for spec in parts_spec}
    for part, cases in parts.items():
        print(f"{part:>14}: {len(cases):5d} cases")
    print(f"{'all':>14}: {len(all_cases):5d} cases, {sum(len(c) for c in parts.values())} in the parts")
    errors = check(all_cases, parts)
    for error in errors:
        print(f"check_test_parts: {error}", file=sys.stderr)
    if errors:
        return 1
    print("check_test_parts: every test case is in exactly one part")
    return 0


if __name__ == "__main__":
    sys.exit(main())
