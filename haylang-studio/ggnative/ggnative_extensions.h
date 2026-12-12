// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

// Internal geometry extension point.
//
// The first phase keeps this API inside the ggnative plugin: built-in geoms
// can migrate to it one by one, and the same narrow context is the basis for
// the public SDK interface in a later phase. Extensions never receive the
// full LayerPaintContext; they get coordinates, prepared points, parameters
// and the small set of style helpers a geom is expected to use.

#include "ggnative_layers.h"

#include <QColor>
#include <QJsonObject>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ggnative {

class LayerPaintContext;

// Narrow view of one layer passed to a GeomExtension.
class PlotGeomContext {
public:
    explicit PlotGeomContext(LayerPaintContext& context);

    QPainter& painter() const;
    QRectF panel() const;
    const QVector<Point>& points() const;
    const QJsonObject& params() const;

    QColor colorFor(int pointIndex) const;
    QColor fixed() const;
    QColor fixedColor() const;
    QColor fixedFill() const;
    double alpha() const;
    bool flip() const;
    bool polar() const;
    bool categoricalX() const;

    double xMin() const;
    double xMax() const;
    double yMin() const;
    double yMax() const;

    QPointF at(double x, double y) const;
    QPointF polarPoint(double x, double y) const;
    double axisStep(bool vertical) const;
    double lineWidthFor(int pointIndex, double fallback) const;
    Qt::PenStyle penStyleFor(int pointIndex) const;
    int groupOf(int pointIndex) const;
    int groupCount() const;

private:
    LayerPaintContext& context_;
};

class GeomExtension {
public:
    virtual ~GeomExtension() = default;

    // Identifier without the "geom_" prefix, for example "crossbar".
    virtual QString id() const = 0;
    virtual QStringList requiredAes() const { return {}; }
    virtual QJsonObject defaultParams() const { return {}; }
    virtual bool paint(PlotGeomContext& context, QString* error) = 0;
};

// Non-owning registry: built-ins are static, plugin extensions stay owned by
// the plugin that created them. The shell will replace/augment the registry
// in the public API phase.
class GeomRegistry {
public:
    void add(GeomExtension* geometry);
    GeomExtension* find(const QString& id) const;
    QStringList ids() const;

private:
    QVector<GeomExtension*> geometries_;
};

GeomRegistry& geomRegistry();

} // namespace ggnative
