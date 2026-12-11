// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "ggnative_layers.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace ggnative {

struct BinPrep {
    bool ok = true;
    QString error;
    QVector<BinGrid> binGrids;
    QVector<HexGrid> hexGrids;
    bool hasBin2d = false;
    bool haveBinCount = false;
    double countMinimum = 0.0;
    double countMaximum = 0.0;
    QJsonObject colorScale;
};

BinPrep prepareBinGrids(const QJsonObject& spec, const QJsonArray& layerSpecs,
                        const QVector<Point>& points, double xMin, double xMax,
                        double yMin, double yMax, bool categoricalX,
                        bool categoricalY);

} // namespace ggnative
