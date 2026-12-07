// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Picks the Hayashi backend for the current platform. Native builds talk to
// hay-server over a pipe; wasm builds call the Hayashi wasm module installed
// on the page as window.qnestoHay.

#if defined(Q_OS_WASM)
#include "econograph_haywasm.h"
#else
#include "econograph_hayserver.h"
#endif

namespace econograph {

#if defined(Q_OS_WASM)
using HayClient = HayWasmClient;
#else
using HayClient = HayServerClient;
#endif

} // namespace econograph
