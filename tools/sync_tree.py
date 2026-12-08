#!/usr/bin/env python3
"""Copie un ou plusieurs dossiers dans un autre, en ne touchant qu'aux fichiers dont le contenu change (`make exemple`).

    python3 tools/sync_tree.py [--keep CHEMIN]... DESTINATION SOURCE [SOURCE...]

DESTINATION devient la réunion des SOURCE (la dernière l'emporte pour un même chemin) : un fichier au contenu identique
garde sa date (le Makefile du projet ne recompile ni ne relie rien pour lui) ; un fichier qui n'est dans aucune source est
retiré, sauf sous un `--keep` (chemin relatif à DESTINATION). Une source absente est ignorée. Affiche le nombre de fichiers
copiés et retirés. Code 0, ou 2 pour un usage incorrect.
"""

import filecmp
import os
import shutil
import sys


def files_of(root):
    out = {}
    for directory, _, names in os.walk(root):
        for name in names:
            path = os.path.join(directory, name)
            out[os.path.relpath(path, root)] = path
    return out


def kept(relative, keep):
    return any(relative == k or relative.startswith(k + os.sep) for k in keep)


def sync(destination, sources, keep):
    wanted = {}
    for source in sources:
        if os.path.isdir(source):
            wanted.update(files_of(source))
    copied = removed = 0
    for relative, source in sorted(wanted.items()):
        target = os.path.join(destination, relative)
        if os.path.isfile(target) and filecmp.cmp(source, target, shallow=False):
            continue
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if os.path.lexists(target) and not os.path.isfile(target):
            shutil.rmtree(target) if os.path.isdir(target) else os.remove(target)
        elif os.path.exists(target):
            os.chmod(target, 0o644)  # une copie en lecture seule (paquet installé) se remplace
        shutil.copyfile(source, target)
        shutil.copymode(source, target)
        copied += 1
    if os.path.isdir(destination):
        for relative, path in files_of(destination).items():
            if relative not in wanted and not kept(relative, keep):
                os.remove(path)
                removed += 1
        for directory, _, _ in sorted(os.walk(destination), key=lambda d: -len(d[0])):
            if directory != destination and not os.listdir(directory) and not kept(os.path.relpath(directory, destination), keep):
                os.rmdir(directory)
    return copied, removed


def main(argv):
    keep = []
    args = []
    i = 0
    while i < len(argv):
        if argv[i] == "--keep" and i + 1 < len(argv):
            keep.append(os.path.normpath(argv[i + 1]))
            i += 2
        else:
            args.append(argv[i])
            i += 1
    if len(args) < 2:
        print(__doc__.strip().splitlines()[2].strip(), file=sys.stderr)
        return 2
    destination, sources = args[0], args[1:]
    os.makedirs(destination, exist_ok=True)
    copied, removed = sync(destination, sources, keep)
    print(f"{destination} : {copied} copié(s), {removed} retiré(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
