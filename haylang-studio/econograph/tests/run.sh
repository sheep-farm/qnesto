#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Builds and runs the econograph engine/data-plane probe against the host.
# The probe is a plugin loaded in isolation: it never touches the real
# econograph plugin, so it can assert on engine and canvas internals.
# Pass a project path to additionally run it and compare against the
# <project>.expected.json sidecar (the golden baseline for the wasm backend).
set -e

here=$(cd "$(dirname "$0")" && pwd)
build="$here/build"
host=${QNESTO:-$here/../../../build/qnesto}

if [ -n "$1" ]; then
    ECONOGRAPH_PROJECT=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
    export ECONOGRAPH_PROJECT
fi

if [ ! -x "$host" ]; then
    echo "host binary not found: $host" >&2
    echo "build the core first (qmake6 ../qnesto.pro && make)" >&2
    exit 2
fi

mkdir -p "$build"
cd "$build"
qmake6 "$here/econograph_probe.pro" >/dev/null
make -j"$(nproc)" >/dev/null

ggnative=${ECONOGRAPH_GGNATIVE:-$here/../../libggnative.so}
if [ -f "$ggnative" ]; then
    ECONOGRAPH_GGNATIVE="$ggnative"
    QNESTO_GGNATIVE="$ggnative"
    export ECONOGRAPH_GGNATIVE QNESTO_GGNATIVE
fi

if [ -z "$HAY_SERVER" ] && command -v hay-server >/dev/null 2>&1; then
    HAY_SERVER=$(command -v hay-server)
    export HAY_SERVER
fi

daemon=${QNESTO_DAEMON:-$here/../../qnesto-daemon}
if [ -x "$daemon" ]; then
    QNESTO_DAEMON="$daemon"
    export QNESTO_DAEMON
fi

QT_QPA_PLATFORM=offscreen "$host" --plugin-dir "$build"
probe_status=$?
[ $probe_status -eq 0 ] || exit $probe_status

if [ -x "$daemon" ]; then
    project="$here/../examples/ols_demo.json"
    out=$("$daemon" run "$project" --quiet) || {
        echo "[FAIL] qnesto-daemon runs a project headless" >&2
        exit 1
    }
    case "$out" in
        *"OLS / model = OLS"*) ;;
        *) echo "[FAIL] qnesto-daemon prints project outputs" >&2; exit 1 ;;
    esac
    tmp=$(mktemp -d)
    "$daemon" run "$project" --quiet --out "$tmp" >/dev/null || {
        rm -rf "$tmp"; echo "[FAIL] qnesto-daemon writes --out files" >&2; exit 1
    }
    if [ ! -s "$tmp/1_data.csv" ] || [ ! -s "$tmp/results.json" ]; then
        rm -rf "$tmp"; echo "[FAIL] qnesto-daemon writes CSV and JSON" >&2; exit 1
    fi
    rm -rf "$tmp"
    echo "[PASS] qnesto-daemon runs headless and writes --out files"
    for example in "$here"/../examples/ggnative_*.json; do
        case "$example" in
            *.expected.json) continue ;;
        esac
        if ! "$daemon" run "$example" --quiet >/dev/null; then
            echo "[FAIL] qnesto-daemon runs $(basename "$example")" >&2
            exit 1
        fi
    done
    echo "[PASS] all ggnative examples run headless"
    if [ -f "$ggnative" ]; then
        rt=$(mktemp -d)
        render_project="$here/../examples/ggnative_gradient.json"
        for ext in pdf svg png; do
            if ! "$daemon" run "$render_project" --quiet \
                    --render "$rt/graph.$ext" --backend "$ggnative" >/dev/null; then
                rm -rf "$rt"
                echo "[FAIL] qnesto-daemon renders $ext" >&2
                exit 1
            fi
            if [ ! -s "$rt/graph.$ext" ]; then
                rm -rf "$rt"
                echo "[FAIL] qnesto-daemon wrote an empty $ext" >&2
                exit 1
            fi
            case "$ext" in
                pdf)
                    if grep -q "/Subtype /Image" "$rt/graph.pdf"; then
                        rm -rf "$rt"
                        echo "[FAIL] daemon PDF embeds a raster image" >&2
                        exit 1
                    fi ;;
                svg)
                    if grep -q "<image" "$rt/graph.svg"; then
                        rm -rf "$rt"
                        echo "[FAIL] daemon SVG embeds a raster image" >&2
                        exit 1
                    fi ;;
            esac
        done
        rm -rf "$rt"
        echo "[PASS] qnesto-daemon renders vector PDF/SVG and PNG"

        det=$(mktemp -d)
        det_project="$here/../examples/ggnative_theme_elements.json"
        for ext in png svg pdf; do
            if ! "$daemon" run "$det_project" --quiet \
                    --render "$det/a.$ext" --backend "$ggnative" >/dev/null ||
               ! "$daemon" run "$det_project" --quiet \
                    --render "$det/b.$ext" --backend "$ggnative" >/dev/null; then
                rm -rf "$det"
                echo "[FAIL] deterministic $ext render did not complete" >&2
                exit 1
            fi
            if ! cmp -s "$det/a.$ext" "$det/b.$ext"; then
                rm -rf "$det"
                echo "[FAIL] $ext output is not deterministic" >&2
                exit 1
            fi
        done
        rm -rf "$det"
        echo "[PASS] repeated PNG/SVG/PDF renders are byte-identical"

        if command -v python3 >/dev/null 2>&1; then
            perf=$(mktemp -d)
            python3 - "$perf" <<'PY'
import json, sys
out = sys.argv[1]
def project(path, rows, geom, extra=""):
    lines = ["input df", "x y"]
    for i in range(rows):
        x = (i * 37) % 1000 / 100.0
        y = (i * 91) % 1000 / 100.0
        lines.append(f"{x} {y}")
    lines += ["end", "", "@OUT[df,1,DataFrame] = df", "", "@GRAPH(df) {",
              "  aes(x = x, y = y)", f"  {geom}", extra,
              '  labs(title = "Perf", x = "x", y = "y")', "  theme_minimal()", "}", ""]
    spec = {"edges": [], "maxIterations": 64, "nextId": 2,
            "nodes": [{"id": 1, "x": 60, "y": 80, "type": 1,
                       "title": "Perf", "pluginType": "", "nIn": 0, "nOut": 1,
                       "inDefaults": [], "inLabels": [], "outLabels": ["df"],
                       "outTypes": ["DataFrame"], "script": "\n".join(lines)}],
            "tolerance": 1e-06}
    with open(path, "w") as handle:
        json.dump(spec, handle)
project(out + "/scatter.json", 10000, "geom_point(size = 2)")
project(out + "/bin2d.json", 100000, "geom_bin2d(bins = 40)")
PY
            measure() {
                local project=$1 threshold=$2 label=$3
                local start end ms rss limit_kb
                local rss_log="$perf/rss.log"
                start=$(date +%s%N)
                if ! QNESTO_REPORT_RSS=1 "$daemon" run "$project" --quiet \
                        --render "$perf/out.png" --backend "$ggnative" \
                        >/dev/null 2>"$rss_log"; then
                    rm -rf "$perf"
                    echo "[FAIL] $label render failed" >&2
                    cat "$rss_log" >&2
                    exit 1
                fi
                end=$(date +%s%N)
                ms=$(( (end - start) / 1000000 ))
                if [ "$ms" -gt "$threshold" ]; then
                    rm -rf "$perf"
                    echo "[FAIL] $label took ${ms}ms (limit ${threshold}ms)" >&2
                    exit 1
                fi
                rss=$(awk -F= '/maxrss_kb=/{print $2}' "$rss_log" | tail -1)
                limit_kb=$(( ${QNESTO_PERF_RSS_MB:-1024} * 1024 ))
                if [ -n "$rss" ] && [ "$rss" -gt "$limit_kb" ]; then
                    rm -rf "$perf"
                    echo "[FAIL] $label used ${rss}KB RSS (limit ${limit_kb}KB)" >&2
                    exit 1
                fi
                if [ -n "$rss" ]; then
                    echo "[PASS] $label ${ms}ms, ${rss}KB RSS (limits ${threshold}ms, ${limit_kb}KB)"
                else
                    echo "[PASS] $label ${ms}ms (limit ${threshold}ms)"
                fi
            }
            measure "$perf/scatter.json" \
                "${QNESTO_PERF_SCATTER_MS:-15000}" "10k scatter performance"
            measure "$perf/bin2d.json" \
                "${QNESTO_PERF_BIN2D_MS:-30000}" "100k bin2d performance"
            rm -rf "$perf"
        fi
    fi
    if command -v python3 >/dev/null 2>&1; then
        python3 "$here/../../daemon/tests/serve.py" "$daemon" "$project" \
            "$here/../examples/ggnative_gradient.json" || exit 1
    fi
fi
