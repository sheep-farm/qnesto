#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
set -e
cd "$(dirname "$0")"
QMAKE=$(command -v qmake6 || command -v qmake)
mkdir -p build && cd build
"$QMAKE" ../quotewatch_tests.pro >/dev/null
make -j"$(nproc)" >/dev/null
QT_QPA_PLATFORM=offscreen ./quotewatch_tests
