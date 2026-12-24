#!/usr/bin/env python3
"""MOD-10 : le même effet écrit dans le moteur et en addon coûte-t-il autant ? (`make addon-cost`, M11 L8)

    addon_cost.py copy --project DIR                     écrit l'addon `bloom-copy` et le jeu de mesure dans le projet DIR
    addon_cost.py measure --exe PROGRAMME --project DIR [--library librenderer.a] [--api opengl,vulkan] [--runs 4]
                          [--frames 460] [--size 1920x1080] [--out FICHIER.json]

`copy` recopie le bloom du moteur (src/renderer/post/bloom.cpp, sa déclaration de post_effects.hpp et ses shaders) dans un addon : même
code, autre espace de noms, autre fichier objet, ses propres shaders, et des passes nommées `copy.bloom...` au lieu de `post.bloom...`.
Le programme de mesure a donc les deux, et la variable ADDON_COST choisit : `engine`, `addon`, `both` (les deux dans la même
exécution, chacun son tour par blocs de 16 images) ou `none` (tools/e2e/addon/speed).

`measure` compare :
  1. l'image : la même, octet pour octet, avec `engine` et `addon` ; différente de `none` (l'effet est bien là) ;
  2. avec `--library` et objdump (Linux) : les instructions de chaque fonction de l'effet, dans l'archive du moteur et dans l'objet de l'addon
     (`create`, qui charge les shaders d'ailleurs, est à part) ;
  3. le temps (rapports `--perf-report`) : celui des passes de l'effet, processeur et carte graphique, dans `runs` lancements `both`
     (la fréquence de la carte change d'un lancement à l'autre, pas d'un bloc à l'autre) ; le travail du processeur pour l'image
     entière, donc aussi le rappel de l'addon à chaque image, dans `runs` paires de lancements (ordre alterné : engine addon, addon
     engine...). La durée de l'image entière n'est pas comparée : elle suit la fréquence de la carte graphique. Pour chaque
     mesure : médiane des lancements, écart moyen et son intervalle de confiance à 95 % (Student). « dans le bruit » : 0 est dedans.
Code 0 ; 1 si l'image diffère, si l'effet est absent, ou si une fonction de l'effet n'a pas les mêmes instructions.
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
FIXTURE = ROOT / "tools/e2e/addon/speed"
# Quantile 0,975 de la loi de Student, par degrés de liberté (paires - 1) ; au-delà : `student`.
STUDENT = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228}
WHOLE = [("travail du processeur, image entière (ms)", lambda r: r["cpuWorkMs"]["median"])]


def measured(report):
    """Faux si le rapport n'a rien mesuré : ses images étaient toutes dans la chauffe (`--frames` trop petit)."""
    effect_passes = [p for p in report["passes"] if p["name"].startswith(("post.bloom", "copy.bloom"))]
    return report["cpuWorkMs"]["samples"] > 0 and all(p["cpuMs"]["samples"] > 0 and (not report["gpuTimers"] or p["gpuMs"]["samples"] > 0)
                                                      for p in effect_passes)


def effect(report, names, which):
    """Temps des passes de l'effet (somme des médianes), ou rien sans minuteries GPU."""
    if which == "gpuMs" and not report["gpuTimers"]:
        return None
    return sum(p[which]["median"] for p in report["passes"] if p["name"].startswith(names))


# ── copy ──────────────────────────────────────────────────────────────────────────────────────────────────────────────
def replace(text, old, new, count):
    found = text.count(old)
    if found != count:
        raise ValueError(f"{old!r} trouvé {found} fois au lieu de {count} : le bloom du moteur a changé, adapter tools/addon_cost.py")
    return text.replace(old, new)


def copied_header(header):
    """Déclaration du bloom (réglages et classe), extraite de post_effects.hpp, dans l'espace de noms de l'addon."""
    found = re.search(r"^struct BloomSettings\n.*?^class BloomFeature .*?^\};\n", header, re.S | re.M)
    if found is None:
        raise ValueError("BloomSettings et BloomFeature introuvables dans post_effects.hpp : adapter tools/addon_cost.py")
    return ("// Written by tools/addon_cost.py from include/orosmo/renderer/post_effects.hpp.\n#pragma once\n\n"
            "#include <orosmo/renderer/post_effects.hpp>\n\nnamespace orosmo::bloom_copy\n{\nusing namespace renderer;\n\n"
            "// Program of a shader of the addon (module.cpp).\n"
            "core::Result<std::shared_ptr<ShaderProgram>> ownProgram(const std::string &fragment);\n\n"
            + replace(found.group(0), '"post.bloom"', '"copy.bloom"', 1) + "\n} // namespace orosmo::bloom_copy\n")


def copied_source(source):
    out = replace(source, '#include "orosmo/renderer/post_effects.hpp"', "#include <bloom_copy.hpp>", 1)
    out = replace(out, "namespace orosmo::renderer\n{", "namespace orosmo::bloom_copy\n{", 1)
    out = replace(out, "feature->context_->fullscreenProgram(", "ownProgram(", 2)
    return "// Written by tools/addon_cost.py from src/renderer/post/bloom.cpp.\n" + out.replace('"post.bloom', '"copy.bloom')


def copied_shader(text):
    """Un shader du bloom : ce qu'il inclut à côté de lui est pris dans le moteur."""
    return re.sub(r'#include "(\w+\.glsl)"', r'#include "post/\1"', text)


def write_changed(path, text):
    """Un fichier inchangé garde sa date : rien n'est recompilé."""
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")


def copy_addon(project):
    read = lambda path: (ROOT / path).read_text(encoding="utf-8")
    addon = project / "addons/bloom-copy"
    write_changed(addon / "module.json", (FIXTURE / "module.json").read_text(encoding="utf-8"))
    write_changed(addon / "src/module.cpp", (FIXTURE / "src/module.cpp").read_text(encoding="utf-8"))
    write_changed(addon / "include/bloom_copy.hpp", copied_header(read("include/orosmo/renderer/post_effects.hpp")))
    write_changed(addon / "src/bloom.cpp", copied_source(read("src/renderer/post/bloom.cpp")))
    for name in ("bloom_down.frag", "bloom_up.frag"):
        write_changed(addon / "shaders" / name, copied_shader(read("shaders/rhi/post/" + name)))
    write_changed(project / "src/main.cpp", (FIXTURE / "game/main.cpp").read_text(encoding="utf-8"))


# ── measure ───────────────────────────────────────────────────────────────────────────────────────────────────────────
def functions(listing):
    """Fonctions de l'effet d'un listing `objdump -dr -C --no-show-raw-insn`, sans adresses : { nom : [instructions] }."""
    out = {}
    current = None
    # Mêmes noms des deux côtés : espace de noms, et « copy » au lieu de « post » dans un nom de passe écrit par une instruction.
    for line in listing.replace("orosmo::bloom_copy::", "orosmo::renderer::").replace("79706f63", "74736f70").splitlines():
        start = re.match(r"^[0-9a-f]+ <(.*)>:$", line)
        if start:
            name = start.group(1)
            current = out.setdefault(name, []) if "BloomFeature" in name else None
        elif line.startswith("Disassembly of section"):
            current = None
        elif current is not None and line.strip():
            text = line.split("\t", 1)[1] if re.match(r"^\s*[0-9a-f]+:\t", line) else line.strip()
            text = re.sub(r"^\s*[0-9a-f]+: (R_\w+)", r"\1", text.strip())  # relocation
            text = re.sub(r"\b[0-9a-f]+ <", "<", text)                      # cible d'un saut : nom et décalage, sans adresse
            text = re.sub(r"-?0x[0-9a-f]+\(%rip\)", "(%rip)", text)         # distance jusqu'à une autre fonction, nommée à côté
            text = re.sub(r"(\.(?:rodata|text|data)[\w.]*)[+-]0x[0-9a-f]+", r"\1", text)  # place dans la section du fichier
            current.append(re.sub(r"\s+", " ", text))
    return out


def compare_code(library, addon_object):
    with tempfile.TemporaryDirectory() as directory:
        native = Path(directory) / "bloom.o"
        native.write_bytes(subprocess.run(["ar", "p", str(library), "bloom.o"], check=True, capture_output=True).stdout)
        listings = [functions(subprocess.run(["objdump", "-dr", "-C", "--no-show-raw-insn", str(path)], check=True, capture_output=True,
                                             text=True, env=dict(os.environ, LC_ALL="C")).stdout) for path in (native, addon_object)]
    engine, addon = listings
    names = sorted(name for name in engine.keys() | addon.keys() if "BloomFeature::create(" not in name)
    return names, [name for name in names if engine.get(name) != addon.get(name)]


def run(exe, variant, api, size, arguments):
    environment = dict(os.environ, ADDON_COST=variant)
    command = [str(exe), "--api", api, "--strict-backend", "--headless", "--size", size, *arguments]
    done = subprocess.run(command, cwd=exe.parent, env=environment, capture_output=True, text=True, errors="replace")
    if done.returncode != 0:
        raise SystemExit(f"{' '.join(command)} (ADDON_COST={variant}) : code {done.returncode}\n{(done.stdout + done.stderr)[-3000:]}")


def report_of(exe, variant, api, options, target):
    run(exe, variant, api, options.size, ["--frames", str(options.frames), "--perf-report", str(target)])
    return json.loads(target.read_text(encoding="utf-8"))


def student(degrees):
    """Quantile 0,975 : table, puis développement autour de la loi normale (juste à 0,001 près au-delà de la table)."""
    z = 1.959964
    return STUDENT.get(degrees) or z + (z**3 + z) / (4 * degrees) + (5 * z**5 + 16 * z**3 + 3 * z) / (96 * degrees**2) \
        + (3 * z**7 + 19 * z**5 + 17 * z**3 - 15 * z) / (384 * degrees**3)


def difference(engine, addon):
    """Écart moyen des paires (addon - moteur) et demi-largeur de son intervalle de confiance à 95 %."""
    gaps = [b - a for a, b in zip(engine, addon)]
    if len(gaps) < 2:
        return gaps[0], float("inf")
    return statistics.mean(gaps), student(len(gaps) - 1) * statistics.stdev(gaps) / len(gaps) ** 0.5


def row(name, engine, addon):
    gap, half = difference(engine, addon)
    return {"metric": name, "engine": engine, "addon": addon, "difference": gap, "interval": half, "noise": abs(gap) <= half}


def table(rows):
    lines = ["| Mesure | Dans le moteur | En addon | Écart (intervalle à 95 %) | |", "|---|---:|---:|---:|---|"]
    return lines + [f"| {r['metric']} | {statistics.median(r['engine']):.3f} | {statistics.median(r['addon']):.3f} | "
                    f"{r['difference']:+.4f} ± {r['interval']:.4f} | {'dans le bruit' if r['noise'] else 'mesurable'} |" for r in rows]


def measure(options):
    exe = Path(options.exe).resolve()
    errors = []
    results = {}
    if options.library and shutil.which("objdump") and shutil.which("ar"):
        objects = sorted(Path(options.project).glob("obj/release/addons/**/bloom*.o"))
        if len(objects) != 1:
            raise SystemExit(f"objet de l'addon introuvable sous {options.project}/obj/release/addons : {objects}")
        names, different = compare_code(options.library, objects[0])
        print(f"Instructions : {len(names) - len(different)} fonctions de l'effet sur {len(names)} identiques")
        errors += [f"instructions différentes : {name}" for name in different]
        if not names:
            errors.append("aucune fonction de l'effet trouvée")
        results["functions"] = {"compared": len(names), "different": different}
    with tempfile.TemporaryDirectory() as directory:
        for api in options.api.split(","):
            pictures = {}
            for variant in ("none", "engine", "addon"):  # chauffe aussi les caches de shaders et de pipelines
                target = Path(directory) / f"{api}-{variant}"
                run(exe, variant, api, options.size, ["--capture", str(target)])
                pictures[variant] = (target / "scene.png").read_bytes()
            if pictures["engine"] != pictures["addon"]:
                errors.append(f"{api} : l'image de l'addon n'est pas celle du moteur")
            if pictures["engine"] == pictures["none"]:
                errors.append(f"{api} : l'effet ne change pas l'image")
            report = lambda variant: report_of(exe, variant, api, options, Path(directory) / "report.json")
            both = [report("both") for _ in range(options.runs)]
            pairs = {"engine": [], "addon": []}
            for index in range(options.runs):
                for variant in (("engine", "addon") if index % 2 == 0 else ("addon", "engine")):
                    pairs[variant].append(report(variant))
            if not all(measured(r) for r in both + pairs["engine"] + pairs["addon"]):
                raise SystemExit(f"{api} : un lancement n'a mesuré aucune image : augmenter --frames (les 60 premières ne comptent pas)")
            first = both[0]
            passes = [sum(p["name"].startswith(names) for p in first["passes"]) for names in ("post.bloom", "copy.bloom")]
            if passes[0] == 0 or passes[0] != passes[1]:
                errors.append(f"{api} : {passes[0]} passes de l'effet dans le moteur, {passes[1]} en addon")
            print(f"\n{api} : {first['device']}, {options.size}, {passes[0]} passes, {options.runs} lancements et {options.runs} paires, "
                  f"{first['frames']['measured']} images mesurées par lancement ; image identique : "
                  f"{'oui' if pictures['engine'] == pictures['addon'] else 'NON'}\n")
            rows = [row(name, [value(r) for r in pairs["engine"]], [value(r) for r in pairs["addon"]]) for name, value in WHOLE]
            for name, which in (("passes de l'effet, carte graphique (ms)", "gpuMs"), ("passes de l'effet, processeur (ms)", "cpuMs")):
                engine, addon = ([effect(r, names, which) for r in both] for names in ("post.bloom", "copy.bloom"))
                if None not in engine:
                    rows.insert(0, row(name, engine, addon))
            print("\n".join(table(rows)), flush=True)
            results[api] = {"device": first["device"], "driver": first["driver"], "metrics": rows}
    if options.out:
        Path(options.out).write_text(json.dumps(results, indent=2, ensure_ascii=False), encoding="utf-8")
    for error in errors:
        print("addon_cost :", error, file=sys.stderr)
    return 1 if errors else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    copy = commands.add_parser("copy")
    copy.add_argument("--project", required=True)
    take = commands.add_parser("measure")
    take.add_argument("--exe", required=True)
    take.add_argument("--project", required=True)
    take.add_argument("--library")
    take.add_argument("--api", default="opengl,vulkan")
    take.add_argument("--runs", type=int, default=4)
    take.add_argument("--frames", type=int, default=460)
    take.add_argument("--size", default="1920x1080")
    take.add_argument("--out")
    options = parser.parse_args()
    if options.command == "copy":
        copy_addon(Path(options.project))
        return 0
    return measure(options)


if __name__ == "__main__":
    sys.exit(main())
