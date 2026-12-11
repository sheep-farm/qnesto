// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "ggnative_types.h"

#include <QColor>
#include <QFont>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ggnative {

struct LayerAes {
    bool hasOverride = false;
    QVector<int> groupOf;
    QStringList names;
    QVector<double> colorValues;
    QVector<char> hasColor;
    QVector<QString> labels;
};

struct BinGrid {
    int nx = 0;
    int ny = 0;
    double wx = 1.0;
    double wy = 1.0;
    QHash<qint64, double> counts;
};

struct HexGrid {
    double radius = 1.0;
    QHash<qint64, double> counts;
};

struct LayerRenderState {
    QPainter* painter = nullptr;
    QRectF plot;
    QVector<Point> points;
    QVector<LayerAes> layerAes;
    QStringList groups;
    QVector<QColor> palette;
    QJsonObject scale;
    QJsonObject aes;
    QJsonArray layers;
    double colorMinimum = 0.0;
    double colorMaximum = 1.0;
    bool continuousColor = false;
    bool flip = false;
    bool categoricalX = false;
    bool categoricalY = false;
    bool xDate = false;
    bool yDate = false;
    bool xReverse = false;
    bool yReverse = false;
    int xTransKind = 0;
    int yTransKind = 0;
    double xMin = 0.0;
    double xMax = 1.0;
    double yMin = 0.0;
    double yMax = 1.0;
    double dataXMin = 0.0;
    double dataXMax = 1.0;
    double sizeMinimum = 0.0;
    double sizeMaximum = 1.0;
    QJsonObject sizeScale;
    double alphaMinimum = 0.0;
    double alphaMaximum = 1.0;
    QJsonObject alphaScale;
    QVector<BinGrid> binGrids;
    QVector<HexGrid> hexGrids;
    bool haveBinCount = false;
    double binCountMinimum = 0.0;
    double binCountMaximum = 0.0;
    QJsonObject binColorScale;
    QFont font;
    QColor ink;
    bool surfaceDark = false;
    QString xName;
    QString yName;
};

// Draws every layer in spec order. The painter is clipped to the plot panel
// for the duration of the call.
bool paintLayers(LayerRenderState& state, QString* error);

} // namespace ggnative
