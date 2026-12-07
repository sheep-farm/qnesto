// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Reflection is a GCC extension. Clang (and therefore Emscripten) cannot
// parse annotations, so those builds rely on the static catalog generated
// by tools/gen_static_catalog.py.
#if defined(QNESTO_NO_REFLECTION)
#define QNESTO_HAS_REFLECTION 0
#elif defined(__cpp_impl_reflection) && !defined(__clang__)
#define QNESTO_HAS_REFLECTION 1
#else
#define QNESTO_HAS_REFLECTION 0
#endif
