#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
set -e
cd "$(dirname "$0")"
QMAKE=$(command -v qmake6 || command -v qmake)
mkdir -p build && cd build
"$QMAKE" ../haylang-studio.pro "$@" >/dev/null
# Regenerate per-plugin Makefiles so header changes update object
# dependencies (a stale dependency can allocate a view with an old size).
make qmake_all >/dev/null
make -j"$(nproc)"
