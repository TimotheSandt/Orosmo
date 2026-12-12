#!/usr/bin/env python3
"""Chemin rejoué de la simulation sans calcul dépendant de la plateforme (SIM-01, A79 lot L3, règle 9).

Les fonctions transcendantes de la bibliothèque C (sin, cos, exp, log, pow...) n'ont pas le même arrondi sous glibc, macOS et
MinGW : une simulation qui s'en sert ne donne pas la même empreinte partout. Ce contrôle refuse, dans les fichiers du chemin
rejoué (DETERMINISTIC_PATHS), ces fonctions, les fonctions de glm qui les appellent, rand()/srand(), les générateurs et
distributions de <random> (algorithmes propres à chaque bibliothèque standard) et la lecture d'une horloge. sqrt, les
opérations + - * / et les comparaisons sont exactes (IEEE 754) et restent permises. Commentaires et chaînes ignorés.
Dans les fichiers des lightmaps (SIGNED_ZERO_PATHS, octets hachés), le signe d'un zéro doit aussi être le même partout : `-v` sur
un vecteur glm vaut -v avec glm 0.9.9 (apt, Linux jusqu'au 2026-12-11) et 0 - v avec glm 1.0 (vcpkg, partout depuis), -0 ou +0
pour une composante nulle (cause de l'écart de la cuisson sous Windows, G1013) ; ce contrôle y refuse donc l'opposé d'un vecteur
glm déclaré dans le fichier (écrire `negated(v)`) et copysign / signbit, qui lisent ce signe. Gardé avec une seule version de glm
(G892) : un projet peut compiler le moteur avec une autre glm, et le comportement de `-v` peut changer d'une version à l'autre. Sort avec 1 s'il trouve quelque chose (`make check`).
"""
import os, re, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
# Dossiers et fichiers du chemin rejoué : boucle de simulation, monde et sauvegarde, générateur, scénario de la démo, paysage de
# `--scene valley` (géométrie générée par graine) ; cuisson des lightmaps (M10 L7c, A138 : mêmes octets sur toutes les plateformes) ;
# BVH à deux niveaux du tracé logiciel (M10 bis L7, EXT-03 : mêmes octets).
DETERMINISTIC_PATHS = [
    "src/sim",
    "include/orosmo/sim",
    "src/scene",
    "include/orosmo/scene",
    "include/orosmo/renderer/lightmap_atlas.hpp",
    "include/orosmo/core/random.hpp",
    "include/orosmo/core/hash.hpp",
    "apps/demo/src/Sim",
    "apps/demo/src/Scene/valley_layout.hpp",
    "apps/demo/src/Scene/valley_layout.cpp",
    "src/renderer/lightmap",
    "src/renderer/triangle_bvh.cpp",
    "include/orosmo/renderer/triangle_bvh.hpp",
    "src/renderer/ray_tracing_bvh.cpp",
    "include/orosmo/renderer/ray_tracing_bvh.hpp",
    "include/orosmo/renderer/lightmap_tracer.hpp",
    "include/orosmo/renderer/lightmap_settings.hpp",
    "include/orosmo/renderer/lightmap_denoise.hpp",
]
# Fichiers où le signe d'un zéro compte aussi (octets de la cuisson hachés et comparés entre plateformes) : préfixes de chemins.
SIGNED_ZERO_PATHS = [
    "src/renderer/lightmap",
    "src/renderer/triangle_bvh.cpp",
    "include/orosmo/renderer/triangle_bvh.hpp",
    "src/renderer/ray_tracing_bvh.cpp",
    "include/orosmo/renderer/ray_tracing_bvh.hpp",
    "include/orosmo/renderer/lightmap_tracer.hpp",
    "include/orosmo/renderer/lightmap_settings.hpp",
    "include/orosmo/renderer/lightmap_denoise.hpp",
]
TRANSCENDENTAL = (r"sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|asinh|acosh|atanh|exp|exp2|expm1|log|log2|log10|log1p|"
                  r"pow|cbrt|hypot|erf|erfc|tgamma|lgamma")
PATTERNS = [
    (re.compile(r"(?<![\w.:>])(?:std::\s*|::\s*)?(?:" + TRANSCENDENTAL + r")[fl]?\s*\("), "transcendental libc function"),
    (re.compile(r"\bglm::\s*(?:" + TRANSCENDENTAL + r"|angleAxis|slerp|eulerAngles|eulerAngleXYZ|yaw|pitch|roll|angle|axis|rotate|"
                r"perspective|lookAt|sphericalRand|linearRand|gaussRand)\s*\("), "glm function built on transcendental functions"),
    (re.compile(r"(?<![\w.:>])(?:std::\s*|::\s*)?s?rand\s*\("), "rand()/srand()"),
    (re.compile(r"\bstd::\s*(?:random_device|mt19937(?:_64)?|minstd_rand0?|default_random_engine|ranlux\w*|knuth_b|\w+_distribution)\b"),
     "<random> engine or distribution"),
    (re.compile(r"\b(?:steady_clock|system_clock|high_resolution_clock)::now\b|(?<![\w.:>])(?:std::\s*|::\s*)?time\s*\("), "clock read"),
]
# Les chaînes brutes (R"x(...)x") passent avant les chaînes ordinaires : un guillemet intérieur y est permis.
STRIP = re.compile(r'//[^\n]*|/\*.*?\*/|(?<!\w)(?:u8|[uUL])?R"(?P<delim>[^ ()\\\s"]{0,16})\(.*?\)(?P=delim)"'
                   r'|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
SOURCE_EXT = (".hpp", ".h", ".cpp", ".cc", ".inl", ".inc")
SIGN_OF_ZERO = re.compile(r"(?<![\w.:>])(?:std::\s*|::\s*)?(?:copysign|signbit)[fl]?\s*\(")
# Noms déclarés comme vecteurs glm dans le fichier (variables, paramètres, membres), puis « -nom » unaire (après un opérateur, une
# parenthèse, une virgule, `?`, `:` ou `return`), éventuellement par un membre (`-impact.normal`) ; `-v.x` (composante) et `--i`
# restent permis.
GLM_VECTOR_NAME = re.compile(r"\b(?:glm::\s*)?[biud]?vec[234]\s*(?:const\b\s*)?&?\s*([A-Za-z_]\w*)\s*(?=[;,=)({\[])")
UNARY_MINUS = re.compile(r"(?:(?<=[=(,?:{\[+*/<>!&|])|(?<=\breturn))\s*-(?!-)\s*"
                         r"([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*)(?!\s*[\[(\w])")
COMPONENTS = set("xyzwrgbastpq")


def strip(text):
    # Un commentaire devient un espace (séparateur, comme en C++), une chaîne "" ; les sauts de ligne sont gardés.
    return STRIP.sub(lambda m: (" " if m.group(0)[0] == "/" else '""') + "\n" * m.group(0).count("\n"), text)


def glm_negations(cleaned):
    """Positions et extraits des « -v » unaires sur un vecteur glm déclaré dans le texte (déjà sans commentaires)."""
    names = set(GLM_VECTOR_NAME.findall(cleaned))
    for m in UNARY_MINUS.finditer(cleaned):
        parts = re.split(r"\.|->", "".join(m.group(1).split()))
        if parts[-1] in names and not (len(parts) > 1 and parts[-1] in COMPONENTS):
            yield m.start(), "-" + "".join(m.group(1).split())


def scan_text(text, signed_zero=False):
    """Liste de (ligne, motif, extrait) pour un texte source ; `signed_zero` : contrôles du signe du zéro en plus."""
    # Motifs appliqués au texte entier (un appel peut couper la ligne entre le nom et la parenthèse) ; le numéro de ligne
    # vient de la position du résultat. Un même motif n'est compté qu'une fois par ligne.
    cleaned = strip(text)
    found = []
    patterns = PATTERNS + ([(SIGN_OF_ZERO, "sign-of-zero test (copysign/signbit)")] if signed_zero else [])
    for pattern, label in patterns:
        seen = set()
        for m in pattern.finditer(cleaned):
            number = cleaned.count("\n", 0, m.start()) + 1
            if number not in seen:
                seen.add(number)
                found.append((number, label, " ".join(m.group(0).split())))
    if signed_zero:
        seen = set()
        for start, excerpt in glm_negations(cleaned):
            number = cleaned.count("\n", 0, start) + 1
            if number not in seen:
                seen.add(number)
                found.append((number, "glm vector negation (sign of zero depends on the glm version; use negated())", excerpt))
    found.sort(key=lambda item: item[0])
    return found


def signed_zero_path(rel):
    return any(rel == p or rel.startswith(p + "/") for p in SIGNED_ZERO_PATHS)


def files(root):
    for rel in DETERMINISTIC_PATHS:
        path = os.path.join(root, rel)
        if os.path.isfile(path):
            yield rel
        elif os.path.isdir(path):
            for directory, _, names in os.walk(path):
                for name in sorted(names):
                    if name.endswith(SOURCE_EXT):
                        yield os.path.relpath(os.path.join(directory, name), root).replace(os.sep, "/")


def main(argv):
    root = argv[1] if len(argv) > 1 else ROOT
    problems = 0
    for rel in files(root):
        with open(os.path.join(root, rel), encoding="utf-8") as f:
            for number, label, excerpt in scan_text(f.read(), signed_zero_path(rel)):
                print(f"{rel}:{number}: {label}: {excerpt}")
                problems += 1
    if problems:
        print(f"check_deterministic_math: {problems} problem(s) in the replayed simulation path (rule 9, A79 L3)")
        return 1
    print("check_deterministic_math: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
