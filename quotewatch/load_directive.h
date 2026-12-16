// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QuoteService;

struct HayashiAppendSpec {
    QString variable;
    QString ticker;
    QString interval = QStringLiteral("1d");
    QString source = QStringLiteral("hay");
};

struct HayashiLoadResult {
    bool ok = false;
    QString error;
    QString script;
    QJsonObject inputs;
    QStringList outputs;
    QVector<HayashiAppendSpec> appends;
    QStringList info;
};

// Resolves @LOAD(...) directives in a Hayashi script against the quote
// database. Directives are replaced by internal variable names bound through
// the hay-server inputs map; the SQLite database is only read.
HayashiLoadResult preprocessHayashiLoads(const QString& script,
                                         const QuoteService* service);
