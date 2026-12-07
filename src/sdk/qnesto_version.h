// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#define QNESTO_VERSION_MAJOR 0
#define QNESTO_VERSION_MINOR 1
#define QNESTO_VERSION_PATCH 0
#define QNESTO_VERSION_STRING "0.1.0"

// The plugin ABI. Bump the suffix on any breaking change to the
// PluginInterface/DaemonInterface/TopComponentInterface vtables; an old
// plugin then fails the qobject_cast with a legible problem instead of
// corrupting memory.
#define QNESTO_PLUGIN_IID "dev.qnesto.QNesto.Plugin/1.0"
