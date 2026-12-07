#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Functional smoke test for the wasm build: boots the app in headless
# Chromium, waits for Qt, and exercises the Hayashi bridge. Screenshots are
# not taken; visual validation belongs to the maintainer.
set -e

here=$(cd "$(dirname "$0")" && pwd)
build="$here/build"
port=${PORT:-8123}
debug_port=${DEBUG_PORT:-9222}
page="http://127.0.0.1:$port/index.html"

if [ ! -f "$build/qnesto.wasm" ] || [ ! -f "$build/wasm/hayashi_lang.js" ]; then
    echo "wasm build missing; run $here/build.sh first" >&2
    exit 2
fi

chromium_bin=${CHROMIUM:-$(command -v chromium || command -v chromium-browser || true)}
if [ -z "$chromium_bin" ]; then
    echo "Chromium not found (set CHROMIUM)" >&2
    exit 2
fi

cd "$build"
python3 -m http.server "$port" >/tmp/qnesto-wasm-http.log 2>&1 &
http_pid=$!
"$chromium_bin" --headless=new --no-sandbox --disable-gpu \
    --remote-debugging-port="$debug_port" \
    --user-data-dir="$build/chrome-profile" "$page" \
    >/tmp/qnesto-wasm-chromium.log 2>&1 &
chrome_pid=$!
trap 'kill $http_pid $chrome_pid 2>/dev/null || true' EXIT INT TERM

sleep 4
CDP_PORT="$debug_port" QNESTO_URL="$page" node "$here/smoke.mjs"
