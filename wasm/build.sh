#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Builds QNesto for WebAssembly: the Qt app with the plugins linked statically
# and the Hayashi wasm session used by the graph canvas.
#
# Requirements:
#   - Qt for WebAssembly (QT_WASM, default ~/Qt-wasm/6.12.0)
#   - Emscripten matching that Qt (source ~/emsdk/emsdk_env.sh)
#   - Hayashi sources (HAYASHI_DIR, default ~/Documents/hayashi)
#   - wasm-bindgen CLI matching Hayashi's Cargo.lock
set -e

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
qt_wasm=${QT_WASM:-$HOME/Qt-wasm/6.12.0}
hayashi=${HAYASHI_DIR:-$HOME/Documents/hayashi}
build="$here/build"

if [ ! -x "$qt_wasm/bin/qmake" ]; then
    echo "Qt for WebAssembly not found: $qt_wasm (set QT_WASM)" >&2
    exit 2
fi
if [ ! -f "$hayashi/Cargo.toml" ]; then
    echo "Hayashi sources not found: $hayashi (set HAYASHI_DIR)" >&2
    exit 2
fi

if [ -f "$HOME/emsdk/emsdk_env.sh" ]; then
    . "$HOME/emsdk/emsdk_env.sh" >/dev/null 2>&1
fi
if ! command -v em++ >/dev/null 2>&1; then
    echo "Emscripten not in PATH (source ~/emsdk/emsdk_env.sh)" >&2
    exit 2
fi

wasm_bindgen=${WASM_BINDGEN:-$(command -v wasm-bindgen || true)}
if [ -z "$wasm_bindgen" ] && [ -x "$HOME/.local/bin/wasm-bindgen" ]; then
    wasm_bindgen="$HOME/.local/bin/wasm-bindgen"
fi
if [ -z "$wasm_bindgen" ]; then
    echo "wasm-bindgen CLI not found" >&2
    exit 2
fi
crate_version=$(awk '/^name = "wasm-bindgen"$/ { found = 1; next }
                     found && /^version = / { gsub(/[version ="]/, ""); print; exit }' \
                "$hayashi/Cargo.lock")
cli_version=$("$wasm_bindgen" --version | awk '{print $2}')
if [ "$crate_version" != "$cli_version" ]; then
    echo "wasm-bindgen $cli_version does not match crate $crate_version" >&2
    echo "install wasm-bindgen-cli --version $crate_version" >&2
    exit 2
fi

mkdir -p "$build"
cd "$build"
"$qt_wasm/bin/qmake" "$root/qnesto.pro" >/dev/null
make -j"$(nproc)"

cargo build --manifest-path "$hayashi/Cargo.toml" --lib --release \
    --target wasm32-unknown-unknown --no-default-features \
    --features "wasm,wasm-bindings,full,plotters"
rm -rf wasm
mkdir -p wasm
"$wasm_bindgen" --target web --out-dir wasm \
    "$hayashi/target/wasm32-unknown-unknown/release/hayashi_lang.wasm"

cp "$here/index.html" index.html
echo "Build ready: $build"
echo "Smoke test: $here/test.sh"
echo "Serve:      cd $build && python3 -m http.server 8123"
