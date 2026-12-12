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
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <cmath>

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
    double zValue = 0.0;
    bool hasZ = false;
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
    // Optional per-row derived columns consumed by after_stat(name).
    virtual QStringList columns() const { return {}; }
    virtual QList<double> column(const QString& /*name*/,
                                 const QList<PlotPoint>& /*points*/,
                                 const QJsonObject& /*params*/) const {
        return {};
    }
};

class TransformExtension {
public:
    virtual ~TransformExtension() = default;
    virtual QString id() const = 0;
    virtual double transform(double value) const = 0;
    virtual double untransform(double value) const = 0;
    virtual bool domain(double value) const {
        return std::isfinite(value);
    }
};

class PaletteExtension {
public:
    virtual ~PaletteExtension() = default;
    virtual QString id() const = 0;
    virtual QList<QColor> colors() const = 0;
};

// Axis/scale preset: supplies breaks and labels for a continuous scale. The
// transform/palette pieces stay in their own extension types.
class ScaleExtension {
public:
    virtual ~ScaleExtension() = default;
    virtual QString id() const = 0;
    virtual QString aesthetic() const = 0; // "x", "y", "color", ...
    virtual bool discrete() const { return false; }
    virtual QList<double> breaks(double, double) const { return {}; }
    virtual QStringList labels(const QList<double>&) const { return {}; }
    // Discrete order/labels and continuous limits, when supplied.
    virtual QJsonArray limits() const { return {}; }
    virtual QStringList discreteLabels() const { return {}; }
};

class PlotExtensionRegistry {
public:
    void addGeom(GeomExtension* geometry) {
        if (geometry && !geometry->id().isEmpty()) geoms_.append(geometry);
    }
    void addStat(StatExtension* stat) {
        if (stat && !stat->id().isEmpty()) stats_.append(stat);
    }
    void addTransform(TransformExtension* transform) {
        if (transform && !transform->id().isEmpty())
            transforms_.append(transform);
    }
    void addPalette(PaletteExtension* palette) {
        if (palette && !palette->id().isEmpty())
            palettes_.append(palette);
    }
    void addScale(ScaleExtension* scale) {
        if (scale && !scale->id().isEmpty()) scales_.append(scale);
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
    TransformExtension* findTransform(const QString& id) const {
        for (TransformExtension* transform : transforms_)
            if (transform && transform->id() == id) return transform;
        return nullptr;
    }
    PaletteExtension* findPalette(const QString& id) const {
        for (PaletteExtension* palette : palettes_)
            if (palette && palette->id() == id) return palette;
        return nullptr;
    }
    ScaleExtension* findScale(const QString& id) const {
        for (ScaleExtension* scale : scales_)
            if (scale && scale->id() == id) return scale;
        return nullptr;
    }
    QList<TransformExtension*> transforms() const { return transforms_; }
    QList<PaletteExtension*> palettes() const { return palettes_; }
    QList<ScaleExtension*> scales() const { return scales_; }
    QStringList transformIds() const {
        QStringList ids;
        for (TransformExtension* transform : transforms_)
            if (transform) ids << transform->id();
        return ids;
    }
    QStringList paletteIds() const {
        QStringList ids;
        for (PaletteExtension* palette : palettes_)
            if (palette) ids << palette->id();
        return ids;
    }
    QStringList scaleIds() const {
        QStringList ids;
        for (ScaleExtension* scale : scales_)
            if (scale) ids << scale->id();
        return ids;
    }
    void clear() {
        geoms_.clear();
        stats_.clear();
        transforms_.clear();
        palettes_.clear();
        scales_.clear();
    }

private:
    QList<GeomExtension*> geoms_;
    QList<StatExtension*> stats_;
    QList<TransformExtension*> transforms_;
    QList<PaletteExtension*> palettes_;
    QList<ScaleExtension*> scales_;
};

class PlotExtensionInterface {
public:
    virtual ~PlotExtensionInterface() = default;
    virtual QList<GeomExtension*> geoms() const { return {}; }
    virtual QList<StatExtension*> stats() const { return {}; }
    virtual QList<TransformExtension*> transforms() const { return {}; }
    virtual QList<PaletteExtension*> palettes() const { return {}; }
    virtual QList<ScaleExtension*> scales() const { return {}; }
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
