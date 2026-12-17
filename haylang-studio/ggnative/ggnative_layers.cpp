// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_layers.h"

#include "ggnative_extensions.h"
#include "ggnative_stats.h"
#include "ggnative_util.h"

#include <QFontMetrics>

#include <algorithm>
#include <cmath>

namespace ggnative {

LayerPaintContext::LayerPaintContext(LayerRenderState& renderState, int index)
    : state(renderState),
      painter(*renderState.painter),
      plot(renderState.plot),
      points(renderState.layerPoints.size() > index &&
                     !renderState.layerPoints[index].isEmpty()
                 ? renderState.layerPoints[index] : renderState.points),
      layerAes(renderState.layerAes),
      layers(renderState.layers),
      palette(renderState.palette),
      scale(renderState.scale),
      groups(renderState.groups),
      binGrids(renderState.binGrids),
      hexGrids(renderState.hexGrids),
      layer(layers.at(index).toObject()),
      la(layerAes[index]) {
    layerIndex = index;
    geom = layer.value(QStringLiteral("geom")).toString();
    params = layer.value(QStringLiteral("params")).toObject();
    fixedColor = QColor(params.value(QStringLiteral("color")).toString());
    if (!fixedColor.isValid()) {
        for (const char* key : {"color.above", "color_above", "above_color"}) {
            const QColor color(params.value(QString::fromLatin1(key)).toString());
            if (color.isValid()) {
                fixedColor = color;
                break;
            }
        }
    }
    fixedFill = QColor(params.value(QStringLiteral("fill")).toString());
    fixed = fixedColor.isValid() ? fixedColor : fixedFill;
    alpha = params.value(QStringLiteral("alpha")).toDouble(0.85);

    colorMinimum = state.colorMinimum;
    colorMaximum = state.colorMaximum;
    continuousColor = state.continuousColor;
    flip = state.flip;
    polar = state.polar;
    polarTheta = state.polarTheta;
    polarStart = state.polarStart;
    polarEnd = state.polarEnd;
    polarInnerRadius = state.polarInnerRadius;
    polarDirection = state.polarDirection;
    categoricalX = state.categoricalX;
    categoricalY = state.categoricalY;
    surfaceDark = state.surfaceDark;
    xTransKind = state.xTransKind;
    yTransKind = state.yTransKind;
    xReverse = state.xReverse;
    yReverse = state.yReverse;
    coordXKind = state.coordXKind;
    coordYKind = state.coordYKind;
    viewScale = state.viewScale;
    selectionActive = state.selectionActive;
    selectionRows = state.selectionRows;
    xMin = state.xMin;
    xMax = state.xMax;
    yMin = state.yMin;
    yMax = state.yMax;
    mapXMin = state.mapXMin;
    mapXMax = state.mapXMax;
    mapYMin = state.mapYMin;
    mapYMax = state.mapYMax;
    dataXMin = state.dataXMin;
    dataXMax = state.dataXMax;
    xName = state.xName;
    yName = state.yName;
    font = state.font;
    ink = state.ink;
    sizeScale = state.sizeScale;
    alphaScale = state.alphaScale;
    lineWidthScale = state.lineWidthScale;
    hasLineWidthParam = params.contains(QStringLiteral("linewidth"));
    lineWidthMinimum = state.lineWidthMinimum;
    lineWidthMaximum = state.lineWidthMaximum;
    sizeMinimum = state.sizeMinimum;
    sizeMaximum = state.sizeMaximum;
    alphaMinimum = state.alphaMinimum;
    alphaMaximum = state.alphaMaximum;
    haveBinCount = state.haveBinCount;
    binCountMinimum = state.binCountMinimum;
    binCountMaximum = state.binCountMaximum;
    binColorScale = state.binColorScale;
    themeLabs = state.themeLabs;

    layerGroupCount = la.hasOverride && la.names.size() > 1
        ? int(la.names.size()) : int(groups.size());
    groupedLayer.resize(std::max(1, layerGroupCount));
    for (int pointIndex = 0; pointIndex < points.size(); ++pointIndex) {
        const int group = groupOf(pointIndex);
        if (group >= 0 && group < groupedLayer.size())
            groupedLayer[group] << points[pointIndex];
    }
}

int LayerPaintContext::groupOf(int pointIndex) const {
    if (la.hasOverride && !la.groupOf.isEmpty())
        return la.groupOf.value(pointIndex, 0);
    return points[pointIndex].group < 0 ? 0 : points[pointIndex].group;
}

QColor LayerPaintContext::colorOf(int pointIndex) const {
    if (la.hasOverride && continuousColor && !la.hasColor.isEmpty() &&
        la.hasColor[pointIndex])
        return gradientColor(la.colorValues[pointIndex], colorMinimum,
                             colorMaximum, scale);
    if (la.hasOverride && !la.groupOf.isEmpty())
        return palette[groupOf(pointIndex) % palette.size()];
    const Point& point = points[pointIndex];
    if (point.hasColorText) {
        const QColor color(point.colorText);
        if (color.isValid()) return color;
    }
    if (continuousColor && point.hasColor)
        return gradientColor(point.colorValue, colorMinimum, colorMaximum,
                             scale);
    return palette[(point.group < 0 ? 0 : point.group) % palette.size()];
}

QString LayerPaintContext::labelOf(int pointIndex) const {
    if (la.hasOverride && !la.labels.isEmpty() &&
        !la.labels[pointIndex].isEmpty())
        return la.labels[pointIndex];
    return points[pointIndex].label;
}

Qt::PenStyle LayerPaintContext::lineStyle() const {
    const QString style =
        params.value(QStringLiteral("linetype")).toString().toLower();
    if (style == QLatin1String("dashed")) return Qt::DashLine;
    if (style == QLatin1String("dotted")) return Qt::DotLine;
    return Qt::SolidLine;
}

Qt::PenStyle LayerPaintContext::penStyleFor(int pointIndex) const {
    const int code = points.value(pointIndex).lineType;
    return code >= 0 ? Qt::PenStyle(code) : lineStyle();
}

QPen LayerPaintContext::styledPen(const QColor& color, double width,
                                  int pointIndex) const {
    QPen pen(color, width);
    QVector<qreal> pattern = points.value(pointIndex).dashPattern;
    if (pattern.isEmpty()) {
        const QString lineType =
            params.value(QStringLiteral("linetype")).toString();
        parseDashPattern(lineType, &pattern);
    }
    if (!pattern.isEmpty()) {
        pen.setStyle(Qt::CustomDashLine);
        pen.setDashPattern(pattern);
    } else {
        pen.setStyle(penStyleFor(pointIndex));
    }
    pen.setCapStyle(Qt::RoundCap);
    return pen;
}

double LayerPaintContext::ax(double x) const {
    const double tx = coordXKind != 0 ? transform(x, coordXKind) : x;
    const double lo = mapXMax != mapXMin ? mapXMin : xMin;
    const double hi = mapXMax != mapXMin ? mapXMax : xMax;
    const double t = (tx - lo) / (hi - lo);
    return xReverse ? plot.right() - t * plot.width()
                    : plot.left() + t * plot.width();
}

double LayerPaintContext::ay(double y) const {
    const double ty = coordYKind != 0 ? transform(y, coordYKind) : y;
    const double lo = mapYMax != mapYMin ? mapYMin : yMin;
    const double hi = mapYMax != mapYMin ? mapYMax : yMax;
    const double t = (ty - lo) / (hi - lo);
    return yReverse ? plot.top() + t * plot.height()
                    : plot.bottom() - t * plot.height();
}

double LayerPaintContext::fx(double x) const {
    const double tx = coordXKind != 0 ? transform(x, coordXKind) : x;
    const double lo = mapXMax != mapXMin ? mapXMin : xMin;
    const double hi = mapXMax != mapXMin ? mapXMax : xMax;
    const double t = (tx - lo) / (hi - lo);
    return xReverse ? plot.top() + t * plot.height()
                    : plot.bottom() - t * plot.height();
}

double LayerPaintContext::fy(double y) const {
    const double ty = coordYKind != 0 ? transform(y, coordYKind) : y;
    const double lo = mapYMax != mapYMin ? mapYMin : yMin;
    const double hi = mapYMax != mapYMin ? mapYMax : yMax;
    const double t = (ty - lo) / (hi - lo);
    return yReverse ? plot.right() - t * plot.width()
                    : plot.left() + t * plot.width();
}

QPointF LayerPaintContext::at(double x, double y) const {
    if (polar) return polarPoint(x, y);
    return flip ? QPointF(fy(y), fx(x)) : QPointF(ax(x), ay(y));
}

QPointF LayerPaintContext::polarOrigin() const { return plot.center(); }

double LayerPaintContext::polarAngle(double theta) const {
    const bool thetaIsY = polarTheta == QLatin1String("y");
    const double lo = thetaIsY ? yMin : xMin;
    const double hi = thetaIsY ? yMax : xMax;
    const double span = hi - lo;
    const double t = span == 0.0 ? 0.0 : (theta - lo) / span;
    return polarStart + polarDirection * t * polarEnd * M_PI / 180.0;
}

double LayerPaintContext::polarRadius(double radius) const {
    const bool thetaIsY = polarTheta == QLatin1String("y");
    const double lo = thetaIsY ? xMin : yMin;
    const double hi = thetaIsY ? xMax : yMax;
    const double span = hi - lo;
    double t = span == 0.0 ? 0.0 : (radius - lo) / span;
    t = polarInnerRadius + (1.0 - polarInnerRadius) * t;
    return t * std::min(plot.width(), plot.height()) / 2.0;
}

QPointF LayerPaintContext::polarPoint(double x, double y) const {
    const bool thetaIsY = polarTheta == QLatin1String("y");
    const double theta = thetaIsY ? y : x;
    const double radius = thetaIsY ? x : y;
    const double angle = polarAngle(theta);
    const double r = polarRadius(radius);
    const QPointF center = polarOrigin();
    return QPointF(center.x() + r * std::sin(angle),
                   center.y() - r * std::cos(angle));
}

double LayerPaintContext::mx(double x) const {
    if (polar) return polarPoint(x, (yMin + yMax) / 2.0).x();
    return flip ? fx(x) : ax(x);
}
double LayerPaintContext::my(double y) const {
    if (polar) return polarPoint((xMin + xMax) / 2.0, y).y();
    return flip ? fy(y) : ay(y);
}

double LayerPaintContext::axisStepFor(bool vertical) const {
    QVector<double> values;
    for (const Point& point : points)
        values << (vertical ? point.y : point.x);
    std::sort(values.begin(), values.end());
    double step = 0.0;
    for (int i = 1; i < values.size(); ++i) {
        const double delta = values[i] - values[i - 1];
        if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
    }
    if (!(step > 0.0)) {
        const double span =
            values.isEmpty() ? 1.0 : values.last() - values.first();
        step = span > 0.0 ? span / 20.0 : 1.0;
    }
    return step;
}

double LayerPaintContext::sizeRadius(double value, double configured) const {
    const QString sizeType =
        sizeScale.value(QStringLiteral("type")).toString();
    if (sizeType == QLatin1String("identity") ||
        sizeType == QLatin1String("manual"))
        return std::max(0.5, value) / 2.0;
    const bool area =
        sizeScale.value(QStringLiteral("type")).toString() ==
        QLatin1String("area");
    const QJsonArray range = sizeScale.value(QStringLiteral("range")).toArray();
    const bool haveRange =
        range.size() >= 2 && range.at(1).toDouble() > 0.0;
    double maximumDiameter = configured > 0.0 ? configured : 8.0;
    double minimumDiameter = std::max(1.5, maximumDiameter * 0.4);
    if (area) {
        maximumDiameter = sizeScale.value(QStringLiteral("max_size"))
                              .toDouble(maximumDiameter);
        minimumDiameter = 0.0;
    } else if (haveRange) {
        minimumDiameter = std::max(0.5, range.at(0).toDouble());
        maximumDiameter = range.at(1).toDouble();
    }
    const QJsonArray limits =
        sizeScale.value(QStringLiteral("limits")).toArray();
    const bool haveLimits = limits.size() >= 2;
    const double low = haveLimits
        ? std::min(limits.at(0).toDouble(), limits.at(1).toDouble())
        : sizeMinimum;
    const double high = haveLimits
        ? std::max(limits.at(0).toDouble(), limits.at(1).toDouble())
        : sizeMaximum;
    double t = high > low ? (value - low) / (high - low) : 0.5;
    t = std::clamp(t, 0.0, 1.0);
    if (sizeType == QLatin1String("binned")) {
        const int bins = std::clamp(
            sizeScale.value(QStringLiteral("bins")).toInt(4), 1, 20);
        t = bins <= 1 ? 0.0 : std::floor(t * bins) / double(bins - 1);
        t = std::clamp(t, 0.0, 1.0);
    }
    if (area) return maximumDiameter * std::sqrt(t) / 2.0;
    return (minimumDiameter +
            (maximumDiameter - minimumDiameter) * std::sqrt(t)) / 2.0;
}

double LayerPaintContext::pointAlpha(const Point& point,
                                     double layerAlpha) const {
    if (!point.hasAlpha) return layerAlpha;
    const QString alphaType =
        alphaScale.value(QStringLiteral("type")).toString();
    if (alphaType == QLatin1String("identity") ||
        alphaType == QLatin1String("manual"))
        return std::clamp(point.alphaValue, 0.0, 1.0);
    const QJsonArray range =
        alphaScale.value(QStringLiteral("range")).toArray();
    const bool haveRange = range.size() >= 2;
    const double rangeLow = haveRange
        ? std::clamp(range.at(0).toDouble(), 0.0, 1.0) : 0.1;
    const double rangeHigh = haveRange
        ? std::clamp(range.at(1).toDouble(), 0.0, 1.0) : 1.0;
    const QJsonArray limits =
        alphaScale.value(QStringLiteral("limits")).toArray();
    const bool haveLimits = limits.size() >= 2;
    const double low = haveLimits
        ? std::min(limits.at(0).toDouble(), limits.at(1).toDouble())
        : alphaMinimum;
    const double high = haveLimits
        ? std::max(limits.at(0).toDouble(), limits.at(1).toDouble())
        : alphaMaximum;
    double t = high > low ? (point.alphaValue - low) / (high - low) : 0.5;
    t = std::clamp(t, 0.0, 1.0);
    if (alphaType == QLatin1String("binned")) {
        const int bins = std::clamp(
            alphaScale.value(QStringLiteral("bins")).toInt(4), 1, 20);
        t = bins <= 1 ? 0.0 : std::floor(t * bins) / double(bins - 1);
        t = std::clamp(t, 0.0, 1.0);
    }
    return std::clamp(layerAlpha * (rangeLow + (rangeHigh - rangeLow) * t),
                      0.02, 1.0);
}

double LayerPaintContext::lineWidthFor(int pointIndex,
                                       double fallback) const {
    const Point point = points.value(pointIndex);
    const QString lineWidthType =
        lineWidthScale.value(QStringLiteral("type")).toString();
    if ((lineWidthType == QLatin1String("identity") ||
         lineWidthType == QLatin1String("manual")) &&
        point.hasLineWidth)
        return std::clamp(point.lineWidthValue, 0.1, 12.0);
    if (!point.hasLineWidth) return fallback;
    const QJsonArray range =
        lineWidthScale.value(QStringLiteral("range")).toArray();
    const bool haveRange = range.size() >= 2;
    double rangeLow = 0.8;
    double rangeHigh = 4.0;
    if (haveRange) {
        rangeLow = std::max(0.0, range.at(0).toDouble());
        rangeHigh = std::max(rangeLow, range.at(1).toDouble());
    } else if (hasLineWidthParam && fallback > 0.0) {
        rangeHigh = fallback;
        rangeLow = std::max(0.4, fallback * 0.35);
    }
    const QJsonArray limits =
        lineWidthScale.value(QStringLiteral("limits")).toArray();
    const bool haveLimits = limits.size() >= 2;
    const double low = haveLimits
        ? std::min(limits.at(0).toDouble(), limits.at(1).toDouble())
        : lineWidthMinimum;
    const double high = haveLimits
        ? std::max(limits.at(0).toDouble(), limits.at(1).toDouble())
        : lineWidthMaximum;
    double t = high > low ? (point.lineWidthValue - low) / (high - low) : 0.5;
    t = std::clamp(t, 0.0, 1.0);
    if (lineWidthType == QLatin1String("binned")) {
        const int bins = std::clamp(
            lineWidthScale.value(QStringLiteral("bins")).toInt(4), 1, 20);
        t = bins <= 1 ? 0.0 : std::floor(t * bins) / double(bins - 1);
        t = std::clamp(t, 0.0, 1.0);
    }
    return rangeLow + (rangeHigh - rangeLow) * t;
}

void LayerPaintContext::drawLineLabel(const QString& text,
                                      const QPointF& position,
                                      double degrees) {
    if (text.isEmpty()) return;
    QFont labelFont = font;
    labelFont.setPointSizeF(std::clamp(
        params.value(QStringLiteral("label.size")).toDouble(9.0), 6.0, 24.0));
    painter.setFont(labelFont);
    QColor color = fixedColor.isValid() ? fixedColor : palette[0];
    color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
    painter.setPen(color);
    const double nudgeX =
        params.value(QStringLiteral("nudge_x")).toDouble(0.0);
    const double nudgeY =
        params.value(QStringLiteral("nudge_y")).toDouble(0.0);
    painter.save();
    painter.translate(position + QPointF(nudgeX, nudgeY));
    painter.rotate(degrees);
    const QFontMetrics labelMetrics(labelFont);
    painter.drawText(
        QRectF(-200, -labelMetrics.height() / 2.0, 400,
               labelMetrics.height()),
        Qt::AlignCenter, text);
    painter.restore();
    painter.setFont(font);
}

QString LayerPaintContext::connectorLabel(const Point& point) const {
    QString text = labelOf(point.index);
    if (text.isEmpty())
        text = params.value(QStringLiteral("label")).toString();
    return text;
}

double LayerPaintContext::readableAngle(double degrees) {
    if (degrees > 90.0) degrees -= 180.0;
    else if (degrees < -90.0) degrees += 180.0;
    return degrees;
}

namespace {
bool isBasicGeom(const QString& geom) {
    static const QStringList names{
        QStringLiteral("point"), QStringLiteral("jitter"),
        QStringLiteral("count"), QStringLiteral("qq"),
        QStringLiteral("line"), QStringLiteral("path"),
        QStringLiteral("qq_line"),
        QStringLiteral("step"), QStringLiteral("area"),
        QStringLiteral("ribbon"), QStringLiteral("smooth"),
        QStringLiteral("bar"), QStringLiteral("col"),
        QStringLiteral("errorbar"), QStringLiteral("pointrange"),
        QStringLiteral("linerange"), QStringLiteral("dotplot")};
    return names.contains(geom);
}

bool isStatsGeom(const QString& geom) {
    static const QStringList names{
        QStringLiteral("freqpoly"), QStringLiteral("histogram"),
        QStringLiteral("density_2d_filled"), QStringLiteral("density_2d"),
        QStringLiteral("ecdf"), QStringLiteral("density"),
        QStringLiteral("bin2d"), QStringLiteral("hex"),
        QStringLiteral("summary"), QStringLiteral("summary_bin"),
        QStringLiteral("boxplot"),
        QStringLiteral("violin"), QStringLiteral("ellipse"),
        QStringLiteral("quantile"), QStringLiteral("contour"),
        QStringLiteral("summary_2d"), QStringLiteral("summary_hex"),
        QStringLiteral("function"), QStringLiteral("contour_filled")};
    return names.contains(geom);
}

bool isAnnotationGeom(const QString& geom) {
    static const QStringList names{
        QStringLiteral("rect"), QStringLiteral("spoke"),
        QStringLiteral("segment"), QStringLiteral("curve"),
        QStringLiteral("tile"), QStringLiteral("rug"),
        QStringLiteral("abline"), QStringLiteral("errorbarh"),
        QStringLiteral("hline"),
        QStringLiteral("vline"), QStringLiteral("text"),
        QStringLiteral("label"), QStringLiteral("text_repel"),
        QStringLiteral("polygon"), QStringLiteral("sf"),
        QStringLiteral("map"), QStringLiteral("blank"),
        QStringLiteral("raster"), QStringLiteral("label_repel")};
    return names.contains(geom);
}
} // namespace

bool paintLayers(LayerRenderState& state, QString* error) {
    if (!state.painter) return false;
    QPainter& painter = *state.painter;
    painter.save();
    painter.setClipRect(state.plot);
    for (int layerIndex = 0; layerIndex < state.layers.size(); ++layerIndex) {
        LayerPaintContext context(state, layerIndex);
        bool ok = true;
        if (qnesto::sdk::GeomExtension* extension =
                findGeomExtension(context.geom)) {
            NativePlotGeomContext extensionContext(context);
            ok = extension->paint(extensionContext, error);
        } else if (qnesto::sdk::StatExtension* stat =
                       findStatExtension(context.geom)) {
            NativePlotGeomContext extensionContext(context);
            ok = stat->paint(extensionContext, error);
        } else if (isBasicGeom(context.geom))
            ok = paintBasicLayer(context, error);
        else if (isStatsGeom(context.geom))
            ok = paintStatsLayer(context, error);
        else if (isAnnotationGeom(context.geom))
            ok = paintAnnotationLayer(context, error);
        else {
            if (error)
                *error = QStringLiteral("ggnative: unsupported geom '%1'")
                             .arg(context.geom);
            ok = false;
        }
        if (!ok) {
            painter.restore();
            return false;
        }
    }
    painter.restore();
    return true;
}

} // namespace ggnative
