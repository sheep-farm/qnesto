// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "quote_types.h"

#include <QString>
#include <QVector>

bool writeCandlesCsv(const QString& path, const QVector<Candle>& candles,
                     QString* error = nullptr);

bool readCandlesCsv(const QString& path, QVector<Candle>* candles,
                    int* skipped = nullptr, QString* error = nullptr);
