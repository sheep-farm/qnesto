// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_extensions.h"

#include <algorithm>

namespace ggnative {
namespace {

class CrossbarGeom final : public GeomExtension {
public:
    QString id() const override { return QStringLiteral("crossbar"); }
    QStringList requiredAes() const override {
        return {QStringLiteral("x"), QStringLiteral("y"),
                QStringLiteral("ymin"), QStringLiteral("ymax")};
    }

    bool paint(PlotGeomContext& c, QString* error) override {
        Q_UNUSED(error);
        QPainter& painter = c.painter();
        const QJsonObject& params = c.params();
        const QVector<Point>& points = c.points();
        double width = params.value(QStringLiteral("width")).toDouble(0.0);
        if (!(width > 0.0))
            width = c.categoricalX() ? 0.6 : c.axisStep(false) * 0.6;
        width = std::clamp(width, (c.xMax() - c.xMin()) / 200.0,
                           (c.xMax() - c.xMin()) / 2.0);
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.2),
            0.5, 4.0);
        for (const Point& point : points) {
            if (!point.hasLo || !point.hasHi) continue;
            QColor color = c.fixed().isValid() ? c.fixed()
                                               : c.colorFor(point.index);
            QColor fill = c.fixedFill().isValid() ? c.fixedFill() : color;
            fill.setAlphaF(std::clamp(c.alpha(), 0.05, 1.0) * 0.45);
            painter.setPen(QPen(color,
                                c.lineWidthFor(point.index, lineWidth)));
            painter.setBrush(fill);
            const QPointF a = c.at(point.x - width / 2.0, point.lo);
            const QPointF b = c.at(point.x + width / 2.0, point.hi);
            painter.drawRect(QRectF(a, b).normalized());
            painter.setPen(QPen(color,
                                c.lineWidthFor(point.index, lineWidth) * 1.6,
                                c.penStyleFor(point.index), Qt::RoundCap));
            painter.drawLine(c.at(point.x - width / 2.0, point.y),
                             c.at(point.x + width / 2.0, point.y));
        }
        return true;
    }
};

CrossbarGeom& crossbarGeom() {
    static CrossbarGeom geometry;
    return geometry;
}

} // namespace

PlotGeomContext::PlotGeomContext(LayerPaintContext& context)
    : context_(context) {}

QPainter& PlotGeomContext::painter() const { return context_.painter; }
QRectF PlotGeomContext::panel() const { return context_.plot; }
const QVector<Point>& PlotGeomContext::points() const {
    return context_.points;
}
const QJsonObject& PlotGeomContext::params() const {
    return context_.params;
}
QColor PlotGeomContext::colorFor(int pointIndex) const {
    return context_.colorOf(pointIndex);
}
QColor PlotGeomContext::fixed() const { return context_.fixed; }
QColor PlotGeomContext::fixedColor() const { return context_.fixedColor; }
QColor PlotGeomContext::fixedFill() const { return context_.fixedFill; }
double PlotGeomContext::alpha() const { return context_.alpha; }
bool PlotGeomContext::flip() const { return context_.flip; }
bool PlotGeomContext::polar() const { return context_.polar; }
bool PlotGeomContext::categoricalX() const {
    return context_.categoricalX;
}
double PlotGeomContext::xMin() const { return context_.xMin; }
double PlotGeomContext::xMax() const { return context_.xMax; }
double PlotGeomContext::yMin() const { return context_.yMin; }
double PlotGeomContext::yMax() const { return context_.yMax; }
QPointF PlotGeomContext::at(double x, double y) const {
    return context_.at(x, y);
}
QPointF PlotGeomContext::polarPoint(double x, double y) const {
    return context_.polarPoint(x, y);
}
double PlotGeomContext::axisStep(bool vertical) const {
    return context_.axisStepFor(vertical);
}
double PlotGeomContext::lineWidthFor(int pointIndex,
                                     double fallback) const {
    return context_.lineWidthFor(pointIndex, fallback);
}
Qt::PenStyle PlotGeomContext::penStyleFor(int pointIndex) const {
    return context_.penStyleFor(pointIndex);
}
int PlotGeomContext::groupOf(int pointIndex) const {
    return context_.groupOf(pointIndex);
}
int PlotGeomContext::groupCount() const {
    return context_.layerGroupCount;
}

void GeomRegistry::add(GeomExtension* geometry) {
    if (!geometry || geometry->id().isEmpty()) return;
    for (GeomExtension*& existing : geometries_) {
        if (existing && existing->id() == geometry->id()) {
            existing = geometry;
            return;
        }
    }
    geometries_.append(geometry);
}

GeomExtension* GeomRegistry::find(const QString& id) const {
    for (GeomExtension* geometry : geometries_)
        if (geometry && geometry->id() == id) return geometry;
    return nullptr;
}

QStringList GeomRegistry::ids() const {
    QStringList result;
    for (GeomExtension* geometry : geometries_)
        if (geometry) result << geometry->id();
    return result;
}

GeomRegistry& geomRegistry() {
    static GeomRegistry registry = [] {
        GeomRegistry result;
        result.add(&crossbarGeom());
        return result;
    }();
    return registry;
}

} // namespace ggnative
