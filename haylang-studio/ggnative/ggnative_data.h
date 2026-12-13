// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "ggnative_layers.h"

#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ggnative {

struct DataPrep {
    bool ok = false;
    QJsonObject aes;
    QString xName;
    QString yName;
    QString colorName;
    QString groupName;
    QString sizeName;
    QString alphaName;
    QString shapeName;
    QString linetypeName;
    QString lineWidthName;
    QString angleName;
    QString radiusName;
    QJsonObject xScaleSpec;
    QJsonObject yScaleSpec;
    bool xDate = false;
    bool yDate = false;
    bool categoricalX = false;
    bool categoricalY = false;
    bool xBinned = false;
    bool yBinned = false;
    bool xReverse = false;
    bool yReverse = false;
    int xTransKind = 0;
    int yTransKind = 0;
    int coordXKind = 0;
    int coordYKind = 0;
    double mapXMin = 0.0;
    double mapXMax = 1.0;
    double mapYMin = 0.0;
    double mapYMax = 1.0;
    QStringList xCategories;
    QStringList yCategories;
    QStringList groups;
    QStringList legendGroups;
    QStringList shapeLabels;
    QStringList sizeManualLabels;
    QStringList alphaManualLabels;
    QStringList lineWidthManualLabels;
    QVector<int> shapeLegendCodes;
    QStringList lineTypeLabels;
    QVector<int> lineTypeStyles;
    QString firstLayerLegend;
    QVector<Point> points;
    QVector<LayerAes> layerAes;
    QVector<QColor> palette;
    QJsonObject scale;
    QJsonObject sizeScale;
    QJsonObject alphaScale;
    QJsonObject lineWidthScale;
    bool continuousColor = false;
    bool hasSizeScale = false;
    bool hasAlphaScale = false;
    bool hasShapeScale = false;
    bool hasLineTypeScale = false;
    bool hasLineWidthScale = false;
    bool hasBin2d = false;
    bool haveBinCount = false;
    double colorMinimum = 0.0;
    double colorMaximum = 1.0;
    double sizeMinimum = 0.0;
    double sizeMaximum = 1.0;
    double alphaMinimum = 0.0;
    double alphaMaximum = 1.0;
    double lineWidthMinimum = 0.0;
    double lineWidthMaximum = 1.0;
    double binCountMinimum = 0.0;
    double binCountMaximum = 0.0;
    double xMin = 0.0;
    double xMax = 1.0;
    double yMin = 0.0;
    double yMax = 1.0;
    double dataXMin = 0.0;
    double dataXMax = 1.0;
    QVector<BinGrid> binGrids;
    QVector<HexGrid> hexGrids;
    QJsonObject binColorScale;
};

DataPrep prepareData(const QJsonObject& spec, const QJsonObject& data,
                     QString* error);

} // namespace ggnative
