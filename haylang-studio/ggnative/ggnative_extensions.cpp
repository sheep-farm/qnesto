// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_extensions.h"

#include <algorithm>

namespace ggnative {
namespace {

namespace sdk = qnesto::sdk;

sdk::PlotExtensionRegistry* pluginRegistry = nullptr;

class CrossbarGeom final : public sdk::GeomExtension {
public:
    QString id() const override { return QStringLiteral("crossbar"); }
    QStringList requiredAes() const override {
        return {QStringLiteral("x"), QStringLiteral("y"),
                QStringLiteral("ymin"), QStringLiteral("ymax")};
    }

    bool paint(sdk::PlotGeomContext& c, QString* error) override {
        Q_UNUSED(error);
        QPainter& painter = c.painter();
        const QJsonObject& params = c.params();
        const QList<sdk::PlotPoint>& points = c.points();
        double width = params.value(QStringLiteral("width")).toDouble(0.0);
        if (!(width > 0.0))
            width = c.categoricalX() ? 0.6 : c.axisStep(false) * 0.6;
        width = std::clamp(width, (c.xMax() - c.xMin()) / 200.0,
                           (c.xMax() - c.xMin()) / 2.0);
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.2),
            0.5, 4.0);
        const QColor fixed = c.fixedColor().isValid() ? c.fixedColor()
                                                      : c.fixedFill();
        for (int i = 0; i < points.size(); ++i) {
            const sdk::PlotPoint& point = points.at(i);
            if (!point.hasRange) continue;
            QColor color = fixed.isValid() ? fixed : c.colorFor(i);
            QColor fill = c.fixedFill().isValid() ? c.fixedFill() : color;
            fill.setAlphaF(std::clamp(c.alpha(), 0.05, 1.0) * 0.45);
            painter.setPen(QPen(color, c.lineWidthFor(i, lineWidth)));
            painter.setBrush(fill);
            const QPointF a = c.map(point.x - width / 2.0, point.lo);
            const QPointF b = c.map(point.x + width / 2.0, point.hi);
            painter.drawRect(QRectF(a, b).normalized());
            painter.setPen(QPen(color, c.lineWidthFor(i, lineWidth) * 1.6,
                                c.penStyleFor(i), Qt::RoundCap));
            painter.drawLine(c.map(point.x - width / 2.0, point.y),
                             c.map(point.x + width / 2.0, point.y));
        }
        return true;
    }
};

CrossbarGeom& crossbarGeom() {
    static CrossbarGeom geometry;
    return geometry;
}

} // namespace

QList<sdk::PlotPoint> toPlotPoints(const QVector<Point>& points) {
    QList<sdk::PlotPoint> result;
    result.reserve(points.size());
    for (const Point& point : points) {
        sdk::PlotPoint prepared;
        prepared.x = point.x;
        prepared.y = point.y;
        prepared.lo = point.lo;
        prepared.hi = point.hi;
        prepared.hasRange = point.hasLo && point.hasHi;
        prepared.xlo = point.xlo;
        prepared.xhi = point.xhi;
        prepared.hasXRange = point.hasXRange;
        prepared.xend = point.xend;
        prepared.yend = point.yend;
        prepared.hasEnd = point.hasEnd;
        prepared.sizeValue = point.sizeValue;
        prepared.hasSize = point.hasSize;
        prepared.alphaValue = point.alphaValue;
        prepared.hasAlpha = point.hasAlpha;
        prepared.shapeCode = point.shapeCode;
        prepared.hasShapeCode = point.hasShapeCode;
        prepared.lineType = point.lineType;
        prepared.lineWidthValue = point.lineWidthValue;
        prepared.hasLineWidth = point.hasLineWidth;
        prepared.group = point.group;
        prepared.index = point.index;
        prepared.label = point.label;
        prepared.zValue = point.zValue;
        prepared.hasZ = point.hasZ;
        result << prepared;
    }
    return result;
}

NativePlotGeomContext::NativePlotGeomContext(LayerPaintContext& context)
    : context_(context), points_(toPlotPoints(context_.points)) {}

QPainter& NativePlotGeomContext::painter() { return context_.painter; }
QRectF NativePlotGeomContext::panel() const { return context_.plot; }
const QList<sdk::PlotPoint>& NativePlotGeomContext::points() const {
    return points_;
}
const QJsonObject& NativePlotGeomContext::params() const {
    return context_.params;
}
QColor NativePlotGeomContext::colorFor(int pointIndex) const {
    return context_.colorOf(pointIndex);
}
QColor NativePlotGeomContext::fixedColor() const {
    return context_.fixedColor;
}
QColor NativePlotGeomContext::fixedFill() const {
    return context_.fixedFill;
}
double NativePlotGeomContext::alpha() const { return context_.alpha; }
bool NativePlotGeomContext::flip() const { return context_.flip; }
bool NativePlotGeomContext::polar() const { return context_.polar; }
bool NativePlotGeomContext::categoricalX() const {
    return context_.categoricalX;
}
double NativePlotGeomContext::xMin() const { return context_.xMin; }
double NativePlotGeomContext::xMax() const { return context_.xMax; }
double NativePlotGeomContext::yMin() const { return context_.yMin; }
double NativePlotGeomContext::yMax() const { return context_.yMax; }
QPointF NativePlotGeomContext::map(double x, double y) const {
    return context_.at(x, y);
}
QPointF NativePlotGeomContext::mapPolar(double x, double y) const {
    return context_.polarPoint(x, y);
}
double NativePlotGeomContext::axisStep(bool vertical) const {
    return context_.axisStepFor(vertical);
}
double NativePlotGeomContext::lineWidthFor(int pointIndex,
                                           double fallback) const {
    return context_.lineWidthFor(pointIndex, fallback);
}
Qt::PenStyle NativePlotGeomContext::penStyleFor(int pointIndex) const {
    return context_.penStyleFor(pointIndex);
}
int NativePlotGeomContext::groupOf(int pointIndex) const {
    return context_.groupOf(pointIndex);
}
int NativePlotGeomContext::groupCount() const {
    return context_.layerGroupCount;
}

sdk::PlotExtensionRegistry* plotExtensions() {
    return pluginRegistry;
}

void setPlotExtensions(sdk::PlotExtensionRegistry* registry) {
    pluginRegistry = registry;
}

sdk::PlotExtensionRegistry& builtinExtensions() {
    static sdk::PlotExtensionRegistry registry = [] {
        sdk::PlotExtensionRegistry result;
        result.addGeom(&crossbarGeom());
        return result;
    }();
    return registry;
}

sdk::GeomExtension* findGeomExtension(const QString& id) {
    if (pluginRegistry) {
        if (sdk::GeomExtension* geometry = pluginRegistry->findGeom(id))
            return geometry;
    }
    return builtinExtensions().findGeom(id);
}

sdk::StatExtension* findStatExtension(const QString& id) {
    if (pluginRegistry) return pluginRegistry->findStat(id);
    return nullptr;
}

sdk::PaletteExtension* findPaletteExtension(const QString& id) {
    if (pluginRegistry) return pluginRegistry->findPalette(id);
    return nullptr;
}

sdk::ScaleExtension* findScaleExtension(const QString& id) {
    if (pluginRegistry) return pluginRegistry->findScale(id);
    return nullptr;
}

sdk::ThemeExtension* findThemeExtension(const QString& id) {
    if (pluginRegistry) return pluginRegistry->findTheme(id);
    return nullptr;
}

sdk::AnnotationExtension* findAnnotationExtension(const QString& id) {
    if (pluginRegistry) return pluginRegistry->findAnnotation(id);
    return nullptr;
}

const sdk::TransformExtension* findTransformExtension(const QString& id) {
    if (pluginRegistry) return pluginRegistry->findTransform(id);
    return nullptr;
}

int extensionTransformKind(const QString& id) {
    if (!pluginRegistry) return 0;
    const QList<sdk::TransformExtension*> transforms =
        pluginRegistry->transforms();
    for (int i = 0; i < transforms.size(); ++i) {
        if (transforms.at(i) && transforms.at(i)->id() == id)
            return 1000 + i;
    }
    return 0;
}

const sdk::TransformExtension* transformExtensionForKind(int kind) {
    if (kind < 1000 || !pluginRegistry) return nullptr;
    const QList<sdk::TransformExtension*> transforms =
        pluginRegistry->transforms();
    const int index = kind - 1000;
    if (index < 0 || index >= transforms.size()) return nullptr;
    return transforms.at(index);
}

} // namespace ggnative
