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
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QSet>
#include <QStringList>
#include <QVector>

namespace ggnative {

struct LayerAes {
    bool hasOverride = false;
    bool inheritAes = true;
    QJsonObject afterStat;
    QVector<Point> points;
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
    QVector<QVector<Point>> layerPoints;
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
    bool polar = false;
    QString polarTheta = QStringLiteral("x");
    double polarStart = 0.0;
    double polarEnd = 360.0;
    double polarInnerRadius = 0.0;
    double polarDirection = 1.0;
    bool categoricalX = false;
    bool categoricalY = false;
    bool xDate = false;
    bool yDate = false;
    bool xReverse = false;
    bool yReverse = false;
    int xTransKind = 0;
    int yTransKind = 0;
    int coordXKind = 0;
    int coordYKind = 0;
    double viewScale = 1.0;
    bool selectionActive = false;
    QSet<int> selectionRows;
    double xMin = 0.0;
    double xMax = 1.0;
    double yMin = 0.0;
    double yMax = 1.0;
    double mapXMin = 0.0;
    double mapXMax = 1.0;
    double mapYMin = 0.0;
    double mapYMax = 1.0;
    double dataXMin = 0.0;
    double dataXMax = 1.0;
    double sizeMinimum = 0.0;
    double sizeMaximum = 1.0;
    QJsonObject sizeScale;
    double alphaMinimum = 0.0;
    double alphaMaximum = 1.0;
    QJsonObject alphaScale;
    QJsonObject lineWidthScale;
    double lineWidthMinimum = 0.0;
    double lineWidthMaximum = 1.0;
    QVector<BinGrid> binGrids;
    QVector<HexGrid> hexGrids;
    bool haveBinCount = false;
    double binCountMinimum = 0.0;
    double binCountMaximum = 0.0;
    QJsonObject binColorScale;
    QJsonObject themeLabs;
    QFont font;
    QColor ink;
    bool surfaceDark = false;
    QString xName;
    QString yName;
};

// Everything one layer needs while it paints: shared scales plus the
// per-layer grouping, style and prepared geometry.
struct LayerPaintContext {
    LayerPaintContext(LayerRenderState& state, int layerIndex);

    LayerRenderState& state;
    QPainter& painter;
    const QRectF& plot;
    const QVector<Point>& points;
    const QVector<LayerAes>& layerAes;
    const QJsonArray& layers;
    const QVector<QColor>& palette;
    const QJsonObject& scale;
    const QStringList& groups;
    const QVector<BinGrid>& binGrids;
    const QVector<HexGrid>& hexGrids;

    QJsonObject layer;
    const LayerAes& la;
    int layerIndex = 0;
    QString geom;
    QJsonObject params;
    QColor fixedColor;
    QColor fixedFill;
    QColor fixed;
    double alpha = 0.85;
    int layerGroupCount = 1;
    QVector<QVector<Point>> groupedLayer;

    double colorMinimum = 0.0;
    double colorMaximum = 1.0;
    bool continuousColor = false;
    bool flip = false;
    bool polar = false;
    QString polarTheta = QStringLiteral("x");
    double polarStart = 0.0;
    double polarEnd = 360.0;
    double polarInnerRadius = 0.0;
    double polarDirection = 1.0;
    bool categoricalX = false;
    bool categoricalY = false;
    bool surfaceDark = false;
    int xTransKind = 0;
    int yTransKind = 0;
    int coordXKind = 0;
    int coordYKind = 0;
    double viewScale = 1.0;
    bool selectionActive = false;
    QSet<int> selectionRows;
    bool xReverse = false;
    bool yReverse = false;
    double xMin = 0.0;
    double xMax = 1.0;
    double yMin = 0.0;
    double yMax = 1.0;
    double mapXMin = 0.0;
    double mapXMax = 1.0;
    double mapYMin = 0.0;
    double mapYMax = 1.0;
    double dataXMin = 0.0;
    double dataXMax = 1.0;
    QString xName;
    QString yName;
    QFont font;
    QColor ink;
    QJsonObject sizeScale;
    QJsonObject alphaScale;
    QJsonObject lineWidthScale;
    bool hasLineWidthParam = false;
    double lineWidthMinimum = 0.0;
    double lineWidthMaximum = 1.0;
    double sizeMinimum = 0.0;
    double sizeMaximum = 1.0;
    double alphaMinimum = 0.0;
    double alphaMaximum = 1.0;
    bool haveBinCount = false;
    double binCountMinimum = 0.0;
    double binCountMaximum = 0.0;
    QJsonObject binColorScale;
    QJsonObject themeLabs;

    int groupOf(int pointIndex) const;
    QColor colorOf(int pointIndex) const;
    QString labelOf(int pointIndex) const;
    Qt::PenStyle lineStyle() const;
    Qt::PenStyle penStyleFor(int pointIndex) const;
    QPen styledPen(const QColor& color, double width, int pointIndex) const;
    double ax(double x) const;
    double ay(double y) const;
    double fx(double x) const;
    double fy(double y) const;
    QPointF at(double x, double y) const;
    QPointF polarOrigin() const;
    QPointF polarPoint(double x, double y) const;
    double polarAngle(double theta) const;
    double polarRadius(double radius) const;
    double mx(double x) const;
    double my(double y) const;
    double axisStepFor(bool vertical) const;
    double sizeRadius(double value, double configured) const;
    double pointAlpha(const Point& point, double layerAlpha) const;
    double lineWidthFor(int pointIndex, double fallback) const;
    void drawLineLabel(const QString& text, const QPointF& position,
                       double degrees);
    QString connectorLabel(const Point& point) const;
    static double readableAngle(double degrees);
};

bool paintBasicLayer(LayerPaintContext& context, QString* error);
bool paintStatsLayer(LayerPaintContext& context, QString* error);
bool paintAnnotationLayer(LayerPaintContext& context, QString* error);

bool paintLayers(LayerRenderState& state, QString* error);

} // namespace ggnative
