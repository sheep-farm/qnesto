// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QString>

namespace econograph {

#if !defined(Q_OS_WASM)
// Resolves qnesto-daemon from QNESTO_DAEMON, the application directory and its
// ancestors, the optional project path, then PATH.
QString findDaemonExecutable(const QString& hint = QString());

// Resolves libggnative.so next to the daemon, application or project.
QString findBackendPlugin(const QString& daemon,
                          const QString& hint = QString());
#endif

} // namespace econograph
