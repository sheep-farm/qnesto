// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "qnesto_version.h"
#include <QWidget>
#include "qnesto_contract.h"

namespace qnesto::sdk {
constexpr char PluginIID[] = QNESTO_PLUGIN_IID;

// caps
namespace caps { constexpr int Closeable = 1; constexpr int Maximizable = 2; }

// MessageEvent enum
enum MessageEvent { Broadcast = 0 };
} // namespace qnesto::sdk


#include <QtPlugin>
Q_DECLARE_INTERFACE(qnesto::sdk::PluginInterface, QNESTO_PLUGIN_IID)
Q_DECLARE_INTERFACE(qnesto::sdk::ExtensionInterface, "dev.qnesto.QNesto.Extension/1.0")
Q_DECLARE_INTERFACE(qnesto::sdk::TopComponentInterface, "dev.qnesto.QNesto.TopComponent/1.0")
Q_DECLARE_INTERFACE(qnesto::sdk::DaemonInterface, "dev.qnesto.QNesto.Daemon/1.0")
