// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

// Optional plot extension points.
//
// A plugin may implement PlotExtensionInterface (on its QObject root) to
// contribute geoms, stats or scales. The shell owns the registry and injects
// it into every backend that implements PlotExtensionAware, so backends never
// talk to extension plugins directly.

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

namespace qnesto::sdk {

// Prepared point handed to extensions. This is a stable, POD-like view of a
// layer row: no internal renderer types leak through the SDK.
struct PlotPoint {
    double x = 0.0;
    double y = 0.0;
    double lo = 0.0;
    double hi = 0.0;
    bool hasRange = false;
    double xlo = 0.0;
    double xhi = 0.0;
    bool hasXRange = false;
    double xend = 0.0;
    double yend = 0.0;
    bool hasEnd = false;
    double sizeValue = 0.0;
    bool hasSize = false;
    double alphaValue = 0.0;
    bool hasAlpha = false;
    int shapeCode = 16;
    bool hasShapeCode = false;
    int lineType = -1;
    double lineWidthValue = 0.0;
    bool hasLineWidth = false;
    int group = -1;
    int index = -1;
    QString label;
};

// Narrow drawing context. Extensions get coordinates, prepared points,
// parameters and style helpers; they do not get the renderer internals.
class PlotGeomContext {
public:
    virtual ~PlotGeomContext() = default;

    virtual QPainter& painter() = 0;
    virtual QRectF panel() const = 0;
    virtual const QList<PlotPoint>& points() const = 0;
    virtual const QJsonObject& params() const = 0;

    virtual QColor colorFor(int pointIndex) const = 0;
    virtual QColor fixedColor() const = 0;
    virtual QColor fixedFill() const = 0;
    virtual double alpha() const = 0;
    virtual bool flip() const = 0;
    virtual bool polar() const = 0;
    virtual bool categoricalX() const = 0;

    virtual double xMin() const = 0;
    virtual double xMax() const = 0;
    virtual double yMin() const = 0;
    virtual double yMax() const = 0;

    virtual QPointF map(double x, double y) const = 0;
    virtual QPointF mapPolar(double x, double y) const = 0;
    virtual double axisStep(bool vertical) const = 0;
    virtual double lineWidthFor(int pointIndex, double fallback) const = 0;
    virtual Qt::PenStyle penStyleFor(int pointIndex) const = 0;
    virtual int groupOf(int pointIndex) const = 0;
    virtual int groupCount() const = 0;
};

class GeomExtension {
public:
    virtual ~GeomExtension() = default;
    virtual QString id() const = 0; // without the "geom_" prefix
    virtual QStringList requiredAes() const { return {}; }
    virtual QJsonObject defaultParams() const { return {}; }
    virtual bool paint(PlotGeomContext& context, QString* error) = 0;
};

// A stat extension paints from prepared points too. Full stat pipelines can
// be layered on later without changing this entry point.
class StatExtension {
public:
    virtual ~StatExtension() = default;
    virtual QString id() const = 0; // without the "stat_" prefix
    virtual QStringList requiredAes() const { return {}; }
    virtual QJsonObject defaultParams() const { return {}; }
    virtual bool paint(PlotGeomContext& context, QString* error) = 0;
};

class PlotExtensionRegistry {
public:
    void addGeom(GeomExtension* geometry) {
        if (geometry && !geometry->id().isEmpty()) geoms_.append(geometry);
    }
    void addStat(StatExtension* stat) {
        if (stat && !stat->id().isEmpty()) stats_.append(stat);
    }
    GeomExtension* findGeom(const QString& id) const {
        for (GeomExtension* geometry : geoms_)
            if (geometry && geometry->id() == id) return geometry;
        return nullptr;
    }
    StatExtension* findStat(const QString& id) const {
        for (StatExtension* stat : stats_)
            if (stat && stat->id() == id) return stat;
        return nullptr;
    }
    QStringList geomIds() const {
        QStringList ids;
        for (GeomExtension* geometry : geoms_)
            if (geometry) ids << geometry->id();
        return ids;
    }
    QStringList statIds() const {
        QStringList ids;
        for (StatExtension* stat : stats_)
            if (stat) ids << stat->id();
        return ids;
    }
    void clear() { geoms_.clear(); stats_.clear(); }

private:
    QList<GeomExtension*> geoms_;
    QList<StatExtension*> stats_;
};

class PlotExtensionInterface {
public:
    virtual ~PlotExtensionInterface() = default;
    virtual QList<GeomExtension*> geoms() const { return {}; }
    virtual QList<StatExtension*> stats() const { return {}; }
};

// Implemented by plot backends that accept extension registries.
class PlotExtensionAware {
public:
    virtual ~PlotExtensionAware() = default;
    virtual void setPlotExtensions(PlotExtensionRegistry* registry) = 0;
};

} // namespace qnesto::sdk

Q_DECLARE_INTERFACE(qnesto::sdk::PlotExtensionInterface,
                    "dev.qnesto.QNesto.PlotExtension/1.0")
Q_DECLARE_INTERFACE(qnesto::sdk::PlotExtensionAware,
                    "dev.qnesto.QNesto.PlotExtensionAware/1.0")
