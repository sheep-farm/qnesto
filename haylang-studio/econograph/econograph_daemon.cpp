// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "econograph_daemon.h"

#if !defined(Q_OS_WASM)

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace econograph {

namespace {
void collectRoots(QStringList* roots, const QString& start) {
    if (start.isEmpty()) return;
    QDir dir(start);
    for (int depth = 0; depth < 8; ++depth) {
        const QString root = dir.absolutePath();
        if (!roots->contains(root)) roots->append(root);
        if (!dir.cdUp()) break;
    }
}
} // namespace

QString findDaemonExecutable(const QString& hint) {
    const QString env = qEnvironmentVariable("QNESTO_DAEMON");
    if (!env.isEmpty()) return env;
    auto executableAt = [](const QString& path) {
        const QFileInfo info(path);
        return info.isFile() && info.isExecutable()
            ? info.absoluteFilePath() : QString();
    };
    QStringList roots;
    collectRoots(&roots, QCoreApplication::applicationDirPath());
    collectRoots(&roots, hint.isEmpty() ? QString()
                                        : QFileInfo(hint).absolutePath());
    for (const QString& root : roots) {
        for (const QString& candidate :
             {root + QStringLiteral("/qnesto-daemon"),
              root + QStringLiteral("/haylang-studio/qnesto-daemon"),
              root + QStringLiteral("/build/qnesto-daemon"),
              root + QStringLiteral("/build/haylang-studio/qnesto-daemon")}) {
            const QString path = executableAt(candidate);
            if (!path.isEmpty()) return path;
        }
    }
    return QStandardPaths::findExecutable(QStringLiteral("qnesto-daemon"));
}

QString findBackendPlugin(const QString& daemon, const QString& hint) {
    QStringList roots;
    collectRoots(&roots, QCoreApplication::applicationDirPath());
    collectRoots(&roots, QFileInfo(daemon).absolutePath());
    collectRoots(&roots, hint.isEmpty() ? QString()
                                        : QFileInfo(hint).absolutePath());
    for (const QString& root : roots) {
        for (const QString& candidate :
             {root + QStringLiteral("/libggnative.so"),
              root + QStringLiteral("/haylang-studio/libggnative.so"),
              root + QStringLiteral("/build/libggnative.so"),
              root + QStringLiteral("/build/haylang-studio/libggnative.so")}) {
            if (QFileInfo(candidate).isFile()) return candidate;
        }
    }
    return {};
}

} // namespace econograph

#endif // !defined(Q_OS_WASM)
