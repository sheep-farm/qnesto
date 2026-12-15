// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QString>
#include <QVector>

bool writeCandlesCsv(const QString& path, const QVector<Candle>& candles,
                     QString* error = nullptr);

bool readCandlesCsv(const QString& path, QVector<Candle>* candles,
                    int* skipped = nullptr, QString* error = nullptr);

// Wide aligned panel: header "date,<column>..."; non-finite values are left empty.
bool writePanelCsv(const QString& path, const QStringList& columns,
                   const QStringList& dates,
                   const QVector<QVector<double>>& rows,
                   QString* error = nullptr);

// Reads one ticker symbol per row (header optional; recognizes symbol/ticker columns).
bool readTickerSymbolsCsv(const QString& path, QStringList* symbols,
                          int* skipped = nullptr, QString* error = nullptr);
