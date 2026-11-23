#!/bin/sh
set -e
cd "$(dirname "$0")"
QMAKE=$(command -v qmake6 || command -v qmake)
mkdir -p build && cd build
"$QMAKE" ../stockdaemon.pro "$@" >/dev/null
make -j"$(nproc)"
