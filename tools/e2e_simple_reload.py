#!/usr/bin/env python3
"""API-29, partie de `make e2e-init` : un projet `orosmo init --simple`, programme lancé, une scène modifiée, recompilée et
rechargée PAR LE PROGRAMME (`--reload auto` : il observe src/ et lance `make game`), sans le fermer ; temps mesuré.

Le projet donné est déjà construit en debug (bibliothèque de jeu avec src/game/scenes.cpp). Le script lance le programme sans
fenêtre (OpenGL), attend qu'il ait pris ses scènes dans la bibliothèque, ajoute à `Level::update` (src/scenes/level.hpp) une
ligne qui écrit un repère une fois (`--source`, `--anchor`, `--kept` : une autre scène, pour l'exemple complet), attend ce repère, vérifie que c'est le même processus, que la scène a gardé ses valeurs
(`hud.line`, écrite par l'ancien code) et que l'exécutable n'a pas été refait ; écrit les temps dans `--record`, échoue au-delà de
`--max` secondes. La source est remise à son contenu d'origine à la fin.
"""
import argparse, os, queue, re, subprocess, sys, threading, time

ANCHOR = "    void update(float) override\n    {\n"
MARK = "e2e-simple: new code, kept line ["


def added(kept):
    return ('        if (data<int>()++ == 0) { std::printf("' + MARK + '%s]\\n", (' + kept + ').c_str()); std::fflush(stdout); }\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--project", required=True)
    ap.add_argument("--exe", default="bin/debug/main", help="programme, relatif au projet")
    ap.add_argument("--max", type=float, default=5.0, help="limite en secondes : modification -> nouveau code en marche")
    ap.add_argument("--record", help="fichier où écrire les mesures")
    ap.add_argument("--source", default="src/scenes/level.hpp", help="scène modifiée, relative au projet (la scène de départ)")
    ap.add_argument("--anchor", default=ANCHOR, help="début de `update` dans la source (\\n pour les fins de ligne)")
    ap.add_argument("--kept", default="hud.line", help="std::string de la scène écrite par l'ancien code, lue par le nouveau")
    a = ap.parse_args()
    project = os.path.abspath(a.project)
    exe = os.path.join(project, *a.exe.split("/"))
    source = os.path.join(project, *a.source.split("/"))
    anchor = a.anchor.replace("\\n", "\n")
    with open(source, "rb") as f:
        code = f.read()
    if anchor.encode() not in code:
        sys.exit(f"e2e_simple_reload : début de `update` introuvable dans {source}")
    changed = code.replace(anchor.encode(), (anchor + added(a.kept)).encode(), 1).replace(b"#include <string>\n", b"#include <cstdio>\n#include <string>\n", 1)

    # La bibliothèque à jour avec la source d'origine (une exécution précédente a pu la construire avec la ligne ajoutée).
    build_type = os.path.basename(os.path.dirname(exe))
    if subprocess.run(["make", "game", f"BUILD_TYPE={build_type}"], cwd=project, stdout=subprocess.DEVNULL).returncode != 0:
        sys.exit("e2e_simple_reload : make game a échoué avant le lancement")
    program = subprocess.Popen([exe, "--api", "opengl", "--headless", "--reload", "auto", "--frames", "100000000"], cwd=project,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    lines = queue.Queue()
    seen = []

    def read():
        for line in program.stdout:
            lines.put(line.rstrip("\r\n"))
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()

    def expect(part, timeout):
        end = time.monotonic() + timeout
        while True:
            try:
                line = lines.get(timeout=max(0.0, end - time.monotonic()))
            except queue.Empty:
                line = None
            if line is not None and part in line:
                return line
            if line is None:
                sys.exit(f"e2e_simple_reload : « {part} » attendu du programme\n" + "\n".join(seen[-40:]))
            seen.append(line)

    try:
        expect("scenes: from the game library", 60)
        if any(MARK in l for l in seen):
            sys.exit("e2e_simple_reload : le repère est écrit avant la modification (bibliothèque périmée)")
        time.sleep(1.5)  # quelques images ; dates de fichiers à la seconde près : make doit voir la modification
        exe_time = os.stat(exe).st_mtime_ns
        start = time.monotonic()
        with open(source, "wb") as f:
            f.write(changed)
        line = expect(MARK, 120)
        reloaded = time.monotonic()
        if program.poll() is not None:
            sys.exit(f"e2e_simple_reload : le programme s'est arrêté ({program.returncode})")
        kept = line[line.index(MARK) + len(MARK):].rstrip("]")
        if not kept:
            sys.exit(f"e2e_simple_reload : la scène n'a pas gardé ses valeurs ({a.kept} vide)\n" + line)
        if os.stat(exe).st_mtime_ns != exe_time:
            sys.exit("e2e_simple_reload : l'exécutable a été refait (seule la bibliothèque de jeu devait l'être)")
    finally:
        if program.poll() is None:
            program.terminate()
            try:
                program.wait(timeout=20)
            except subprocess.TimeoutExpired:
                program.kill()
        with open(source, "wb") as f:
            f.write(code)

    total = reloaded - start
    def last(part):  # la fin de la dernière ligne du journal qui contient `part`, sans les couleurs
        found = [re.sub(r"\x1b\[[0-9;]*m", "", l) for l in seen if part in l]
        return " ; " + found[-1].split("scenes: ")[-1] if found else ""

    report = (f"projet --simple, --reload auto : enregistrement -> nouveau code en marche : {total:.2f} s (limite {a.max:g} s) ; "
              f"valeurs gardées ({a.kept} = « {kept} »)" + last("scenes: Built in") + last("scenes: Reloaded ("))
    print("e2e_simple_reload : " + report)
    if a.record:
        with open(a.record, "w", encoding="utf-8") as f:
            f.write(report + "\n")
    if total > a.max:
        sys.exit(f"e2e_simple_reload : {total:.2f} s dépasse la limite de {a.max:g} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
