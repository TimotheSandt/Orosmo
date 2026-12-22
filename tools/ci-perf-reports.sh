#!/bin/sh
# CI (M10 bis L21, A157 point 9) : rapports de performance `--perf-report` des scènes de la démo, sans seuil.
# Lancé par .github/workflows/perf.yml (pushes vers dev et main) ; la même commande marche en local.
#
# Usage : sh tools/ci-perf-reports.sh <dossier de sortie> [binaire release de la démo]
#
# Écrit, pour chaque scène et chaque API, <dossier>/<scène>-<api>.json (rapport JSON, docs/PERF_BUDGETS.md) et
# <dossier>/<scène>-<api>.log (sortie de la démo), puis <dossier>/summary.md (tableaux de tools/perf_report.py).
# Échoue seulement si un lancement de la démo échoue (code de sortie non nul ou rapport absent) : aucun seuil de temps.
#
# Binaire : sans 2e argument, apps/demo/bin/release/Orosmo s'il existe (nom donné par le Makefile racine depuis M10 bis L18,
# G1213 fermé), sinon apps/demo/bin/release/{{PROJECT_NAME}} (démo construite sans le Makefile racine, ou avant L18).
#
# Variables (défauts entre parenthèses) :
#   PERF_APIS      APIs mesurées ("opengl vulkan")
#   PERF_SCENES    configurations mesurées ("default hud mixed valley anim lighting"), voir scene_options ci-dessous
#   PERF_SIZE      taille de l'image (1280x720)
#   PERF_FRAMES    images par rapport (120 ; le premier quart n'est pas mesuré) ; PERF_LIGHTING_FRAMES pour `lighting` (24)
#   PERF_RUNNER    préfixe de chaque lancement, par exemple "xvfb-run -a -s '-screen 0 1280x720x24'" (vide)
set -eu

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    echo "usage: sh tools/ci-perf-reports.sh <output directory> [demo release binary]" >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
# Le dossier est à ce script : les rapports d'un lancement précédent (autres scènes ou API) n'entrent pas dans le résumé.
rm -f "$out"/*.json "$out"/*.log "$out"/summary.md

if [ $# -eq 2 ]; then
    bin=$2
elif [ -x "$root/apps/demo/bin/release/Orosmo" ]; then
    bin=$root/apps/demo/bin/release/Orosmo
else
    bin="$root/apps/demo/bin/release/{{PROJECT_NAME}}"
fi
if [ ! -x "$bin" ]; then
    echo "ci-perf-reports: demo binary not found: $bin (make all-release first)" >&2
    ls -l "$root/apps/demo/bin/release" >&2 2>/dev/null || true
    exit 1
fi

apis=${PERF_APIS:-opengl vulkan}
scenes=${PERF_SCENES:-default hud mixed valley anim lighting}
size=${PERF_SIZE:-1280x720}
frames=${PERF_FRAMES:-120}
lighting_frames=${PERF_LIGHTING_FRAMES:-24}
runner=${PERF_RUNNER:-}

# Options de chaque configuration : celles du tableau « Scènes de la démo » de docs/PERF_BUDGETS.md.
scene_options() {
    case "$1" in
        default) echo "--ui off" ;;
        hud) echo "--ui hud" ;;
        mixed) echo "--ui off --scene mixed" ;;
        valley) echo "--ui off --scene valley" ;;
        anim) echo "--ui off --scene anim" ;;
        lighting) echo "--scene lighting" ;;
        *) return 1 ;;
    esac
}

echo "demo: $bin"
echo "apis: $apis ; scenes: $scenes ; size: $size ; frames: $frames (lighting: $lighting_frames)"
failed=""
for scene in $scenes; do
    if ! options=$(scene_options "$scene"); then
        echo "ci-perf-reports: unknown scene '$scene'" >&2
        exit 2
    fi
    n=$frames
    [ "$scene" = lighting ] && n=$lighting_frames
    for api in $apis; do
        report="$out/$scene-$api.json"
        log="$out/$scene-$api.log"
        rm -f "$report"
        start=$(date +%s)
        status=0
        # eval ne découpe que $runner (préfixe voulu en plusieurs mots) et $options (table fixe de scene_options) ; les autres
        # valeurs, dont celles des variables d'environnement, restent entre guillemets à l'évaluation.
        eval "$runner" '"$bin" --headless --size "$size" --api "$api" --strict-backend --perf-report "$report" --perf-frames "$n"' \
            "$options" > "$log" 2>&1 || status=$?
        seconds=$(( $(date +%s) - start ))
        if [ "$status" -ne 0 ] || [ ! -s "$report" ]; then
            echo "FAILED $scene $api (exit $status, ${seconds}s); last lines of $log:"
            tail -n 30 "$log" || true
            failed="$failed $scene-$api"
        else
            echo "ok     $scene $api (${seconds}s)"
        fi
    done
done

# Résumé : tableaux de tools/perf_report.py, le GPU et le pilote de chaque API (lus dans les rapports), puis le processeur.
set -- "$out"/*.json
if [ -e "$1" ]; then
    if ! python3 "$root/tools/perf_report.py" "$@" --passes --top 5 > "$out/summary.md"; then
        echo "tools/perf_report.py failed on these reports." > "$out/summary.md"
        failed="$failed perf_report.py"
    fi
    python3 - "$@" >> "$out/summary.md" <<'EOF' || true
import json, sys
seen = set()
for path in sys.argv[1:]:
    with open(path, encoding="utf-8") as stream:
        report = json.load(stream)
    seen.add((report["api"], report["device"], report["driver"]))
print()
print("Devices: " + " ; ".join(f"{api}: {device}, {driver}" for api, device, driver in sorted(seen)))
EOF
    # llvmpipe et lavapipe rendent sur le processeur : son modèle change d'un runner à l'autre, et les temps avec lui.
    cpu=$(grep -m1 '^model name' /proc/cpuinfo 2>/dev/null | sed 's/^[^:]*: *//') || cpu=""
    echo "CPU: ${cpu:-unknown}, $(nproc 2>/dev/null || echo '?') threads" >> "$out/summary.md"
else
    echo "No report written." > "$out/summary.md"
fi

if [ -n "$failed" ]; then
    echo "ci-perf-reports: failed:$failed" >&2
    exit 1
fi
echo "ci-perf-reports: $(ls "$out"/*.json | wc -l) reports in $out"
