#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Builds the Hayashi wasm session and checks it against hay-server.
# The wasm module is a build artifact and is not committed.
#
# Requirements:
#   - rust wasm32-unknown-unknown standard library (Arch: rust-wasm)
#   - wasm-bindgen CLI matching the wasm-bindgen crate in Cargo.lock
set -e

here=$(cd "$(dirname "$0")" && pwd)
hayashi=${HAYASHI_DIR:-$HOME/Documents/hayashi}
out="$here/build/wasm"

if [ ! -f "$hayashi/Cargo.toml" ]; then
    echo "Hayashi source not found: $hayashi (set HAYASHI_DIR)" >&2
    exit 2
fi

wasm_bindgen=${WASM_BINDGEN:-$(command -v wasm-bindgen || true)}
if [ -z "$wasm_bindgen" ]; then
    echo "wasm-bindgen CLI not found (cargo install wasm-bindgen-cli)" >&2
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

cd "$hayashi"
cargo build --lib --release --target wasm32-unknown-unknown \
    --no-default-features --features "wasm,wasm-bindings,full,plotters"

rm -rf "$out"
mkdir -p "$out"
"$wasm_bindgen" --target nodejs --out-dir "$out" \
    target/wasm32-unknown-unknown/release/hayashi_lang.wasm

WASM_DIR="$out" node "$here/wasm_parity.js"
