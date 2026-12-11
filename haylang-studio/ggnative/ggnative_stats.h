// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "ggnative_types.h"

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace ggnative {

bool summaryValue(const QVector<double>& sorted, const QString& method,
                  double* value);
bool summaryStats(QVector<double> values, const QString& method,
                  const QString& error, const QString& minMethod,
                  const QString& maxMethod, double* center, double* low,
                  double* high);

void histogramFor(const QVector<Point>& source, const QJsonObject& params,
                  double low, double high, QVector<double>* edges,
                  QVector<double>* counts);
void densityFor(const QVector<Point>& source, const QJsonObject& params,
                double xMin, double xMax, QVector<double>* curveX,
                QVector<double>* curveY);

} // namespace ggnative
