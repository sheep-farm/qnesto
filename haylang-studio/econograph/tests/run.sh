#!/bin/sh
# Builds and runs the econograph engine/data-plane probe against the host.
# The probe is a plugin loaded in isolation: it never touches the real
# econograph plugin, so it can assert on engine and canvas internals.
set -e

here=$(cd "$(dirname "$0")" && pwd)
build="$here/build"
host=${QNESTO:-$here/../../../build/qnesto}

if [ ! -x "$host" ]; then
    echo "host binary not found: $host" >&2
    echo "build the core first (qmake6 ../qnesto.pro && make)" >&2
    exit 2
fi

mkdir -p "$build"
cd "$build"
qmake6 "$here/econograph_probe.pro" >/dev/null
make -j"$(nproc)" >/dev/null

if [ -z "$HAY_SERVER" ] && command -v hay-server >/dev/null 2>&1; then
    HAY_SERVER=$(command -v hay-server)
    export HAY_SERVER
fi

QT_QPA_PLATFORM=offscreen "$host" --plugin-dir "$build"
