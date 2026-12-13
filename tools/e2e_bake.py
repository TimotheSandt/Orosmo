#!/usr/bin/env python3
"""M10 L7b : `orosmo bake` de bout en bout, sur le projet de tools/e2e/bake (make e2e-bake, make e2e-init).

    python3 tools/e2e_bake.py --project DIR --tool OROSMO [--api opengl] [--quality low] [--record FICHIER]

Le projet (créé par `orosmo init --simple`, sources de tools/e2e/bake/src) a quatre scènes : `menu` (sans fichier), `salle`,
`couloir` (sondes cuites) et `atelier` (M10 L7c-7 : objets qui contribuent, lightmaps seules ; M10 L7c-8 : dont un modèle glTF),
un fichier chacune sous
assets/lighting/. Vérifie :
  1. `orosmo bake` : code 0, les trois fichiers écrits (et rien pour `menu`, sautée), une ligne `baked` par scène ;
     `atelier` : « OGBL » v2 avec les sections des lightmaps (LMPG, LMOB, SCNH) ; `salle`, `couloir` : sans elles ;
  2. un second bake (scènes nommées) donne les mêmes octets (même machine, G972 ; lightmaps : partout, règle 9) ;
  3. scène inconnue : code non nul, message qui la nomme, aucun fichier touché ;
  4. scène nommée sans fichier : code 1, message clair ;
  5. (M10 L7c-7) le jeu démarré sur `atelier` (BAKE_E2E_SCENE, --headless) relit son fichier : lightmaps chargées pour ses
     quatre objets (trois formes et, M10 L7c-8, un modèle glTF), aucun avertissement de scène différente, code 0 ; avec
     --capture DIR, l'image (scene.png) est gardée.
Code 0 si tout passe, 1 sinon. La construction du jeu est faite par `orosmo bake` (rien à refaire si le projet est à jour).
"""

import argparse
import os
import subprocess
import sys
import time

FILES = {"salle": "assets/lighting/salle.oglight", "couloir": "assets/lighting/couloir.oglight",
         "atelier": "assets/lighting/atelier.oglight"}
LIGHTMAPPED = {"atelier"}  # M10 L7c-7 : scènes dont le fichier a des lightmaps


QUALITY = []


def bake(tool, project, api, *args):
    command = [tool, "bake", *args, "--api", api, *QUALITY, "-C", project]
    started = time.monotonic()
    done = subprocess.run(command, capture_output=True, text=True)
    out = done.stdout + done.stderr
    print(f"$ orosmo bake {' '.join(args)} --api {api}   (code {done.returncode}, {time.monotonic() - started:.1f} s)")
    print("\n".join("    " + line for line in out.splitlines() if not line.startswith(("  CXX", "  LD", "  CUI"))))
    return done.returncode, out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--project", required=True)
    parser.add_argument("--tool", required=True)
    parser.add_argument("--api", default="opengl")
    parser.add_argument("--quality", choices=["low", "medium", "high"], help="--quality of orosmo bake (CI : low, rendu logiciel)")
    parser.add_argument("--record")
    parser.add_argument("--capture", help="M10 L7c-7 : dossier de l'image de la scène `atelier` relue")
    a = parser.parse_args()
    if a.quality:
        QUALITY.extend(["--quality", a.quality])
    project = os.path.abspath(a.project)
    errors = []
    log = []

    def check(condition, message):
        if not condition:
            errors.append(message)

    for path in FILES.values():
        if os.path.exists(os.path.join(project, path)):
            os.remove(os.path.join(project, path))

    code, out = bake(a.tool, project, a.api)
    log.append(out)
    check(code == 0, f"orosmo bake: code {code}")
    for scene, path in FILES.items():
        check(os.path.getsize(os.path.join(project, path)) > 0 if os.path.isfile(os.path.join(project, path)) else False,
              f"{path} not written")
        check(any(line.split()[:2] == ["baked", scene] and path in line for line in out.splitlines()),
              f"no `baked {scene} {path}` line")
    check(any(line.split()[:2] == ["skip", "menu"] for line in out.splitlines()), "menu not skipped")
    check(not os.path.exists(os.path.join(project, "assets/lighting/menu.oglight")), "menu baked")
    check("3 scene(s) baked, 1 without a file, 0 failed" in out, "summary line missing")
    first = {}
    for scene, path in FILES.items():
        if os.path.isfile(os.path.join(project, path)):
            with open(os.path.join(project, path), "rb") as f:
                first[scene] = f.read()
    # M10 L7c-7 : « OGBL » v2 (magic puis version 2) ; les sections des lightmaps seulement là où des objets contribuent.
    for scene, data in first.items():
        check(data[:4] == b"OGBL" and int.from_bytes(data[4:8], "little") == 2, f"{scene}: not an OGBL v2 file")
        has = all(tag in data for tag in (b"LMPG", b"LMOB", b"SCNH"))
        check(has == (scene in LIGHTMAPPED), f"{scene}: lightmap sections {'missing' if scene in LIGHTMAPPED else 'present'}")

    code, out = bake(a.tool, project, a.api, "salle", "couloir", "atelier")
    log.append(out)
    check(code == 0, f"second bake: code {code}")
    for scene, path in FILES.items():
        with open(os.path.join(project, path), "rb") as f:
            check(f.read() == first.get(scene), f"{path}: the second bake gave other bytes (G972)")

    stamps = {p: os.path.getmtime(os.path.join(project, p)) for p in FILES.values() if os.path.isfile(os.path.join(project, p))}
    code, out = bake(a.tool, project, a.api, "salle", "cave")
    log.append(out)
    check(code != 0 and "no scene named cave" in out, "unknown scene accepted")
    check(all(os.path.getmtime(os.path.join(project, p)) == t for p, t in stamps.items()), "unknown scene: a file was rewritten")

    code, out = bake(a.tool, project, a.api, "menu")
    log.append(out)
    check(code == 1 and "declares no baked lighting file" in out, "scene without file: not a clear failure")

    # M10 L7c-7 : relecture du fichier aux lightmaps par le jeu lui-même, sans fenêtre.
    exe = os.path.join(project, "bin", "debug", "main" + (".exe" if os.name == "nt" else ""))
    command = [exe, "--api", a.api, "--headless", "--frames", "20"]
    if a.capture:
        os.makedirs(a.capture, exist_ok=True)
        command = [exe, "--api", a.api, "--headless", "--capture", os.path.abspath(a.capture), "--capture-frames", "10"]
    done = subprocess.run(command, cwd=project, capture_output=True, text=True, errors="replace",
                          env=dict(os.environ, BAKE_E2E_SCENE="atelier"))
    out = done.stdout + done.stderr
    log.append(out)
    print(f"$ BAKE_E2E_SCENE=atelier {' '.join(command[1:])}   (code {done.returncode})")
    check(done.returncode == 0, f"atelier read back: code {done.returncode}")
    check("Lightmaps loaded: 4 object(s)" in out, "atelier: lightmaps not loaded (3 shapes and 1 model expected)")
    check("made for another scene" not in out, "atelier: the lightmaps do not match the scene")

    if a.record:
        with open(a.record, "w", encoding="utf-8") as f:
            f.write("\n".join(log))
    if errors:
        print("e2e-bake : ÉCHEC\n  " + "\n  ".join(errors))
        return 1
    print("e2e-bake : OK (trois scènes cuites dont une aux lightmaps, mêmes octets au second bake, scène inconnue et scène sans "
          "fichier refusées, lightmaps relues par le jeu)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
