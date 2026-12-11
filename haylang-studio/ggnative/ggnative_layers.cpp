// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_layers.h"

#include "ggnative_stats.h"
#include "ggnative_util.h"

#include <QFontMetrics>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace ggnative {

bool paintLayers(LayerRenderState& state, QString* error) {
    if (!state.painter) return false;
    QPainter& painter = *state.painter;
    const QRectF& plot = state.plot;
    const QVector<Point>& points = state.points;
    const QVector<LayerAes>& layerAes = state.layerAes;
    const QJsonArray& layers = state.layers;
    const QVector<QColor>& palette = state.palette;
    const QJsonObject& scale = state.scale;
    const double colorMinimum = state.colorMinimum;
    const double colorMaximum = state.colorMaximum;
    const bool continuousColor = state.continuousColor;
    const bool flip = state.flip;
    const bool categoricalX = state.categoricalX;
    const bool categoricalY = state.categoricalY;
    const bool surfaceDark = state.surfaceDark;
    const int xTransKind = state.xTransKind;
    const int yTransKind = state.yTransKind;
    const bool xReverse = state.xReverse;
    const bool yReverse = state.yReverse;
    const double xMin = state.xMin;
    const double xMax = state.xMax;
    const double yMin = state.yMin;
    const double yMax = state.yMax;
    const QFont font = state.font;
    const QColor ink = state.ink;
    const QStringList& groups = state.groups;
    const QString& xName = state.xName;
    const QString& yName = state.yName;
    auto pointColor = [&](const Point& point) {
        if (continuousColor && point.hasColor)
            return gradientColor(point.colorValue, colorMinimum, colorMaximum,
                                 scale);
        return palette[(point.group < 0 ? 0 : point.group) % palette.size()];
    };

    auto ax = [&](double x) {
        const double t = (x - xMin) / (xMax - xMin);
        return xReverse ? plot.right() - t * plot.width()
                        : plot.left() + t * plot.width();
    };
    auto ay = [&](double y) {
        const double t = (y - yMin) / (yMax - yMin);
        return yReverse ? plot.top() + t * plot.height()
                        : plot.bottom() - t * plot.height();
    };
    auto fx = [&](double x) {
        const double t = (x - xMin) / (xMax - xMin);
        return xReverse ? plot.top() + t * plot.height()
                        : plot.bottom() - t * plot.height();
    };
    auto fy = [&](double y) {
        const double t = (y - yMin) / (yMax - yMin);
        return yReverse ? plot.right() - t * plot.width()
                        : plot.left() + t * plot.width();
    };
    auto at = [&](double x, double y) {
        return flip ? QPointF(fy(y), fx(x)) : QPointF(ax(x), ay(y));
    };
    auto mx = [&](double x) { return flip ? fx(x) : ax(x); };
    auto my = [&](double y) { return flip ? fy(y) : ay(y); };

    auto axisStepFor = [&](bool vertical) {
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
            const double span = values.isEmpty()
                ? 1.0 : values.last() - values.first();
            step = span > 0.0 ? span / 20.0 : 1.0;
        }
        return step;
    };

    const QJsonObject sizeScale = state.sizeScale;
    const QJsonArray sizeRange =
        sizeScale.value(QStringLiteral("range")).toArray();
    const bool haveSizeRange =
        sizeRange.size() >= 2 && sizeRange.at(1).toDouble() > 0.0;
    const double scaleDiameterMin =
        haveSizeRange ? std::max(0.5, sizeRange.at(0).toDouble()) : 0.0;
    const double scaleDiameterMax =
        haveSizeRange ? sizeRange.at(1).toDouble() : 0.0;
    const QJsonArray sizeLimits =
        sizeScale.value(QStringLiteral("limits")).toArray();
    const bool haveSizeLimits = sizeLimits.size() >= 2;
    const double sizeLimitLow =
        haveSizeLimits ? sizeLimits.at(0).toDouble() : state.sizeMinimum;
    const double sizeLimitHigh =
        haveSizeLimits ? sizeLimits.at(1).toDouble() : state.sizeMaximum;
    auto sizeRadius = [&](double value, double configured) {
        double maximumDiameter = configured > 0.0 ? configured : 8.0;
        double minimumDiameter = std::max(1.5, maximumDiameter * 0.4);
        if (haveSizeRange) {
            minimumDiameter = scaleDiameterMin;
            maximumDiameter = scaleDiameterMax;
        }
        const double low = haveSizeLimits
            ? std::min(sizeLimitLow, sizeLimitHigh) : state.sizeMinimum;
        const double high = haveSizeLimits
            ? std::max(sizeLimitLow, sizeLimitHigh) : state.sizeMaximum;
        double t = high > low ? (value - low) / (high - low) : 0.5;
        t = std::clamp(t, 0.0, 1.0);
        return (minimumDiameter +
                (maximumDiameter - minimumDiameter) * std::sqrt(t)) / 2.0;
    };

    const QJsonObject alphaScale = state.alphaScale;
    const QJsonArray alphaRange =
        alphaScale.value(QStringLiteral("range")).toArray();
    const bool haveAlphaRange = alphaRange.size() >= 2;
    const double alphaRangeLow = haveAlphaRange
        ? std::clamp(alphaRange.at(0).toDouble(), 0.0, 1.0) : 0.1;
    const double alphaRangeHigh = haveAlphaRange
        ? std::clamp(alphaRange.at(1).toDouble(), 0.0, 1.0) : 1.0;
    const QJsonArray alphaLimits =
        alphaScale.value(QStringLiteral("limits")).toArray();
    const bool haveAlphaLimits = alphaLimits.size() >= 2;
    const double alphaLimitLow = haveAlphaLimits
        ? alphaLimits.at(0).toDouble() : state.alphaMinimum;
    const double alphaLimitHigh = haveAlphaLimits
        ? alphaLimits.at(1).toDouble() : state.alphaMaximum;
    auto alphaLevel = [&](double value) {
        const double low = haveAlphaLimits
            ? std::min(alphaLimitLow, alphaLimitHigh) : state.alphaMinimum;
        const double high = haveAlphaLimits
            ? std::max(alphaLimitLow, alphaLimitHigh) : state.alphaMaximum;
        double t = high > low ? (value - low) / (high - low) : 0.5;
        t = std::clamp(t, 0.0, 1.0);
        return alphaRangeLow + (alphaRangeHigh - alphaRangeLow) * t;
    };
    auto pointAlpha = [&](const Point& point, double layerAlpha) {
        if (!point.hasAlpha) return layerAlpha;
        return std::clamp(layerAlpha * alphaLevel(point.alphaValue), 0.02, 1.0);
    };

    const QVector<BinGrid>& binGrids = state.binGrids;
    const QVector<HexGrid>& hexGrids = state.hexGrids;
    const bool haveBinCount = state.haveBinCount;
    const double binCountMinimum = state.binCountMinimum;
    const double binCountMaximum = state.binCountMaximum;
    const QJsonObject binColorScale = state.binColorScale;
    const double dataXMin = state.dataXMin;
    const double dataXMax = state.dataXMax;

    painter.save();
    painter.setClipRect(plot);
    for (int layerIndex = 0; layerIndex < layers.size(); ++layerIndex) {
        const QJsonObject layer = layers.at(layerIndex).toObject();
        const LayerAes& la = layerAes[layerIndex];
        auto groupOf = [&](int pointIndex) {
            if (la.hasOverride && !la.groupOf.isEmpty())
                return la.groupOf.value(pointIndex, 0);
            return points[pointIndex].group < 0 ? 0 : points[pointIndex].group;
        };
        auto colorOf = [&](int pointIndex) {
            if (la.hasOverride && continuousColor && !la.hasColor.isEmpty() &&
                la.hasColor[pointIndex])
                return gradientColor(la.colorValues[pointIndex],
                                     colorMinimum, colorMaximum, scale);
            if (la.hasOverride && !la.groupOf.isEmpty())
                return palette[groupOf(pointIndex) % palette.size()];
            return pointColor(points[pointIndex]);
        };
        auto labelOf = [&](int pointIndex) {
            if (la.hasOverride && !la.labels.isEmpty() &&
                !la.labels[pointIndex].isEmpty())
                return la.labels[pointIndex];
            return points[pointIndex].label;
        };
        const int layerGroupCount =
            la.hasOverride && la.names.size() > 1
                ? int(la.names.size()) : int(groups.size());
        QVector<QVector<Point>> groupedLayer(qMax(1, layerGroupCount));
        for (int pointIndex = 0; pointIndex < points.size(); ++pointIndex) {
            const int group = groupOf(pointIndex);
            if (group >= 0 && group < groupedLayer.size())
                groupedLayer[group] << points[pointIndex];
        }
        const QString geom = layer.value(QStringLiteral("geom")).toString();
        const QJsonObject params = layer.value(QStringLiteral("params")).toObject();
        const QColor fixedColor(params.value(QStringLiteral("color")).toString());
        const QColor fixedFill(params.value(QStringLiteral("fill")).toString());
        QColor fixed = fixedColor.isValid() ? fixedColor : fixedFill;
        const double alpha = params.value(QStringLiteral("alpha")).toDouble(0.85);
        auto lineStyle = [&]() {
            const QString style = params.value(QStringLiteral("linetype")).toString().toLower();
            if (style == QLatin1String("dashed")) return Qt::DashLine;
            if (style == QLatin1String("dotted")) return Qt::DotLine;
            return Qt::SolidLine;
        };
        auto drawLineLabel = [&](const QString& text,
                                 const QPointF& position,
                                 double degrees) {
            if (text.isEmpty()) return;
            QFont labelFont = font;
            labelFont.setPointSizeF(std::clamp(
                params.value(QStringLiteral("label.size")).toDouble(9.0),
                6.0, 24.0));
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
        };
        auto connectorLabel = [&](const Point& point) {
            QString text = labelOf(point.index);
            if (text.isEmpty())
                text = params.value(QStringLiteral("label")).toString();
            return text;
        };
        auto readableAngle = [](double degrees) {
            if (degrees > 90.0) degrees -= 180.0;
            else if (degrees < -90.0) degrees += 180.0;
            return degrees;
        };
        if (geom == QLatin1String("point") ||
            geom == QLatin1String("jitter")) {
            const double configuredSize =
                params.value(QStringLiteral("size")).toDouble(4.0);
            const double radius = configuredSize / 2.0;
            const int layerShape = parsePointShape(params);
            const bool jitter = geom == QLatin1String("jitter");
            double width = 0.0;
            double height = 0.0;
            if (jitter) {
                width = params.contains(QStringLiteral("width"))
                    ? params.value(QStringLiteral("width")).toDouble(0.4)
                    : axisStepFor(false) * 0.4;
                height = params.contains(QStringLiteral("height"))
                    ? params.value(QStringLiteral("height")).toDouble(0.4)
                    : axisStepFor(true) * 0.4;
            }
            const int maxPoints =
                params.value(QStringLiteral("max_points")).toInt(0);
            int stride = 1;
            if (maxPoints > 0 && points.size() > maxPoints)
                stride = (points.size() + maxPoints - 1) / maxPoints;
            for (int pointIndex = 0; pointIndex < points.size();
                 ++pointIndex) {
                if (stride > 1 && pointIndex % stride != 0) continue;
                const Point& point = points[pointIndex];
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                color.setAlphaF(pointAlpha(point,
                                           std::clamp(alpha, 0.05, 1.0)));
                double x = point.x;
                double y = point.y;
                if (jitter) {
                    x += jitterUnit(point.index, 1.0) * width / 2.0;
                    y += jitterUnit(point.index, 78.233) * height / 2.0;
                }
                const double markerRadius = point.hasSize
                    ? sizeRadius(point.sizeValue, configuredSize)
                    : radius;
                drawPointMarker(
                    painter, at(x, y),
                    point.hasShapeCode ? point.shapeCode : layerShape,
                    color, markerRadius);
            }
        } else if (geom == QLatin1String("line") || geom == QLatin1String("path") ||
                   geom == QLatin1String("step")) {
            const double width = params.value(QStringLiteral("linewidth")).toDouble(1.6);
            for (int group = 0; group < groupedLayer.size(); ++group) {
                QVector<Point> line = groupedLayer[group];
                if (line.size() < 2) continue;
                if (geom != QLatin1String("path"))
                    std::sort(line.begin(), line.end(),
                              [](const Point& a, const Point& b) { return a.x < b.x; });
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
                QPainterPath path;
                path.moveTo(at(line[0].x, line[0].y));
                const QString direction =
                    params.value(QStringLiteral("direction"))
                        .toString().toLower();
                for (int i = 1; i < line.size(); ++i) {
                    if (geom == QLatin1String("step")) {
                        if (direction == QLatin1String("vh")) {
                            path.lineTo(at(line[i - 1].x, line[i].y));
                        } else if (direction == QLatin1String("mid")) {
                            const double middle =
                                (line[i - 1].x + line[i].x) / 2.0;
                            path.lineTo(at(middle, line[i - 1].y));
                            path.lineTo(at(middle, line[i].y));
                        } else {
                            path.lineTo(at(line[i].x, line[i - 1].y));
                        }
                    }
                    path.lineTo(at(line[i].x, line[i].y));
                }
                painter.drawPath(path);
            }
        } else if (geom == QLatin1String("area") || geom == QLatin1String("ribbon")) {
            const bool ribbon = geom == QLatin1String("ribbon");
            const double baseline = (yTransKind == 0 && yMin <= 0.0 && yMax >= 0.0)
                ? 0.0 : yMin;
            const double alpha = std::clamp(
                params.value(QStringLiteral("alpha")).toDouble(0.35), 0.05, 1.0);
            QString position = params.value(QStringLiteral("position")).toString();
            if (position.isEmpty())
                position = (!ribbon && groupedLayer.size() > 1)
                    ? QStringLiteral("stack") : QStringLiteral("identity");
            const bool stack = !ribbon && yTransKind == 0 &&
                               (position == QLatin1String("stack") ||
                                position == QLatin1String("fill"));
            const bool fill = stack && position == QLatin1String("fill");
            QVector<QVector<Point>> grouped;
            grouped.reserve(groupedLayer.size());
            for (const QVector<Point>& source : groupedLayer) {
                QVector<Point> filtered;
                for (const Point& point : source) {
                    if (ribbon && (!point.hasLo || !point.hasHi)) continue;
                    filtered << point;
                }
                grouped << filtered;
            }
            QHash<double, double> positiveTotal;
            QHash<double, double> negativeTotal;
            if (fill) {
                for (const QVector<Point>& source : grouped) {
                    for (const Point& point : source) {
                        if (point.y >= 0.0) positiveTotal[point.x] += point.y;
                        else negativeTotal[point.x] += -point.y;
                    }
                }
            }
            QHash<double, double> positiveBase;
            QHash<double, double> negativeBase;
            for (int group = 0; group < grouped.size(); ++group) {
                QVector<Point> line = grouped[group];
                if (line.size() < 2) continue;
                std::sort(line.begin(), line.end(),
                          [](const Point& a, const Point& b) { return a.x < b.x; });
                QPolygonF polygon;
                if (stack) {
                    QVector<QPointF> top;
                    QVector<QPointF> bottom;
                    for (const Point& point : line) {
                        double value = point.y;
                        if (fill) {
                            const double total = point.y >= 0.0
                                ? positiveTotal.value(point.x)
                                : negativeTotal.value(point.x);
                            value = total > 0.0 ? point.y / total : 0.0;
                        }
                        double low = 0.0;
                        double high = 0.0;
                        if (value >= 0.0) {
                            low = positiveBase.value(point.x);
                            high = low + value;
                            positiveBase[point.x] = high;
                        } else {
                            high = negativeBase.value(point.x);
                            low = high + value;
                            negativeBase[point.x] = low;
                        }
                        top << at(point.x, high);
                        bottom << at(point.x, low);
                    }
                    polygon = QPolygonF(top);
                    for (int i = bottom.size() - 1; i >= 0; --i)
                        polygon << bottom[i];
                } else {
                    for (const Point& point : line)
                        polygon << at(point.x, ribbon ? point.hi : point.y);
                    for (int i = line.size() - 1; i >= 0; --i)
                        polygon << at(line[i].x, ribbon ? line[i].lo : baseline);
                }
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                color.setAlphaF(alpha);
                painter.setPen(Qt::NoPen);
                painter.setBrush(color);
                painter.drawPolygon(polygon);
                if (fixedColor.isValid()) {
                    QColor outline = fixedColor;
                    outline.setAlphaF(alpha);
                    painter.setPen(QPen(
                        outline,
                        std::clamp(params.value(QStringLiteral("linewidth"))
                                       .toDouble(1.0),
                                   0.5, 4.0),
                        lineStyle()));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawPolygon(polygon);
                }
            }
        } else if (geom == QLatin1String("smooth")) {
            const bool byGroup = groupedLayer.size() > 1;
            const int count = byGroup ? groupedLayer.size() : 1;
            const QString method =
                params.value(QStringLiteral("method")).toString().toLower();
            const bool loess = method == QLatin1String("loess");
            const double span =
                params.value(QStringLiteral("span")).toDouble(0.75);
            for (int group = 0; group < count; ++group) {
                const QVector<Point> set =
                    byGroup ? groupedLayer[group] : points;
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                const bool se =
                    params.value(QStringLiteral("se")).toBool(true);
                QVector<double> curveX;
                QVector<double> curveY;
                QVector<double> curveSe;
                if (loess) {
                    const LoessCurve curve =
                        loessFit(set, span, xMin, xMax);
                    if (!curve.valid) continue;
                    curveX = curve.x;
                    curveY = curve.y;
                    curveSe = curve.se;
                } else {
                    const Fit result = fit(set);
                    if (!result.valid) continue;
                    curveX = {xMin, xMax};
                    curveY = {result.at(xMin), result.at(xMax)};
                    curveSe = {result.se(xMin), result.se(xMax)};
                    if (result.n <= 2) curveSe = {0.0, 0.0};
                }
                if (se && curveX.size() >= 2) {
                    QPainterPath band;
                    QVector<QPointF> lower, upper;
                    for (int i = 0; i < curveX.size(); ++i) {
                        const double width = 1.96 * curveSe.value(i, 0.0);
                        lower << at(curveX[i], curveY[i] - width);
                        upper << at(curveX[i], curveY[i] + width);
                    }
                    band.moveTo(lower.first());
                    for (int i = 1; i < lower.size(); ++i)
                        band.lineTo(lower[i]);
                    for (int i = upper.size() - 1; i >= 0; --i)
                        band.lineTo(upper[i]);
                    band.closeSubpath();
                    QColor fill = color;
                    fill.setAlpha(42);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(fill);
                    painter.drawPath(band);
                }
                painter.setPen(QPen(color,
                                    params.value(QStringLiteral("linewidth"))
                                        .toDouble(2.0),
                                    Qt::SolidLine, Qt::RoundCap));
                painter.setBrush(Qt::NoBrush);
                if (loess) {
                    QPainterPath path;
                    path.moveTo(at(curveX.first(), curveY.first()));
                    for (int i = 1; i < curveX.size(); ++i)
                        path.lineTo(at(curveX[i], curveY[i]));
                    painter.drawPath(path);
                } else {
                    painter.drawLine(at(curveX.first(), curveY.first()),
                                     at(curveX.last(), curveY.last()));
                }
            }
        } else if (geom == QLatin1String("bar") || geom == QLatin1String("col")) {
            const QString barStat =
                params.value(QStringLiteral("stat")).toString().toLower();
            const bool countBars =
                barStat == QLatin1String("count") || yName.isEmpty();
            QVector<Point> countedPoints;
            if (countBars) {
                std::map<std::pair<double, int>, Point> aggregate;
                for (const Point& point : points) {
                    const auto key =
                        std::make_pair(point.x, groupOf(point.index));
                    auto it = aggregate.find(key);
                    if (it == aggregate.end()) {
                        Point counted = point;
                        counted.y = 0.0;
                        counted.weight = 0.0;
                        it = aggregate.insert({key, counted}).first;
                    }
                    it->second.y += point.weight;
                }
                for (const auto& entry : aggregate)
                    countedPoints << entry.second;
            }
            const QVector<Point>& barPoints =
                countBars ? countedPoints : points;
            double width =
                params.value(QStringLiteral("width")).toDouble(0.0);
            if (categoricalX) {
                if (!(width > 0.0)) width = 0.8;
                width = std::clamp(width, 0.05, 0.95);
            } else {
                QVector<double> xs;
                for (const Point& point : barPoints) xs << point.x;
                std::sort(xs.begin(), xs.end());
                double step = 0.0;
                for (int i = 1; i < xs.size(); ++i) {
                    const double delta = xs[i] - xs[i - 1];
                    if (delta > 0.0 && (step == 0.0 || delta < step))
                        step = delta;
                }
                if (!(width > 0.0))
                    width = step > 0.0 ? step * 0.8
                                       : (xMax - xMin) / 20.0;
                width = std::clamp(width, (xMax - xMin) / 200.0,
                                   (xMax - xMin) / 3.0);
            }
            QString position = params.value(QStringLiteral("position")).toString();
            if (position.isEmpty())
                position = layerGroupCount > 1 ? QStringLiteral("stack")
                                               : QStringLiteral("identity");
            const bool dodge = position == QLatin1String("dodge") &&
                               layerGroupCount > 1;
            const bool stack = yTransKind == 0 && layerGroupCount > 1 &&
                               (position == QLatin1String("stack") ||
                                position == QLatin1String("fill"));
            const bool fill = stack && position == QLatin1String("fill");
            QHash<double, double> positiveTotal;
            QHash<double, double> negativeTotal;
            if (fill) {
                for (const Point& point : barPoints) {
                    if (point.y >= 0.0) positiveTotal[point.x] += point.y;
                    else negativeTotal[point.x] += -point.y;
                }
            }
            std::map<double, std::set<int>> xGroups;
            if (dodge)
                for (const Point& point : barPoints)
                    xGroups[point.x].insert(groupOf(point.index));
            const double baseline = (yTransKind == 0 && yMin <= 0.0 && yMax >= 0.0)
                ? 0.0 : yMin;
            auto drawBar = [&](int pointIndex, double bottom, double top,
                               double center, double slot) {
                QColor color = fixed.isValid() ? fixed : colorOf(pointIndex);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color.darker(120), 0.8));
                painter.setBrush(color);
                if (flip) {
                    const double v0 = mx(center - slot / 2.0);
                    const double v1 = mx(center + slot / 2.0);
                    const double h0 = my(bottom);
                    const double h1 = my(top);
                    painter.drawRect(
                        QRectF(QPointF(std::min(h0, h1), std::min(v0, v1)),
                               QPointF(std::max(h0, h1), std::max(v0, v1))));
                } else {
                    const double x0 = mx(center - slot / 2.0);
                    const double x1 = mx(center + slot / 2.0);
                    const double y0 = my(bottom);
                    const double y1 = my(top);
                    painter.drawRect(
                        QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                               QPointF(std::max(x0, x1), std::max(y0, y1))));
                }
            };
            if (stack) {
                QHash<double, double> positiveBase;
                QHash<double, double> negativeBase;
                for (int group = 0; group < layerGroupCount; ++group) {
                    for (const Point& point : barPoints) {
                        if (groupOf(point.index) != group)
                            continue;
                        double value = point.y;
                        if (fill) {
                            const double total = point.y >= 0.0
                                ? positiveTotal.value(point.x)
                                : negativeTotal.value(point.x);
                            value = total > 0.0 ? point.y / total : 0.0;
                        }
                        double bottom = 0.0;
                        double top = 0.0;
                        if (value >= 0.0) {
                            bottom = positiveBase.value(point.x);
                            top = bottom + value;
                            positiveBase[point.x] = top;
                        } else {
                            top = negativeBase.value(point.x);
                            bottom = top + value;
                            negativeBase[point.x] = bottom;
                        }
                        drawBar(point.index, bottom, top, point.x, width);
                    }
                }
            } else {
                for (const Point& point : barPoints) {
                    double center = point.x;
                    double slot = width;
                    if (dodge) {
                        const std::set<int>& set = xGroups[point.x];
                        const int count = int(set.size());
                        const int positionIndex = int(std::distance(
                            set.begin(), set.find(groupOf(point.index))));
                        slot = width / std::max(1, count);
                        center = point.x +
                                 (positionIndex - (count - 1) / 2.0) * slot;
                    }
                    drawBar(point.index, baseline, point.y, center, slot);
                }
            }
        } else if (geom == QLatin1String("freqpoly")) {
            QString position =
                params.value(QStringLiteral("position")).toString();
            const bool stack = position == QLatin1String("stack") &&
                               layerGroupCount > 1;
            const double lineWidth = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.6),
                0.5, 6.0);
            QVector<double> edges;
            QVector<QVector<double>> countsByGroup(groupedLayer.size());
            for (int group = 0; group < groupedLayer.size(); ++group)
                histogramFor(groupedLayer[group], params, dataXMin, dataXMax, &edges,
                              &countsByGroup[group]);
            QVector<double> base(edges.size() - 1, 0.0);
            for (int group = 0; group < countsByGroup.size(); ++group) {
                const QVector<double>& counts = countsByGroup[group];
                if (counts.isEmpty()) continue;
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color, lineWidth, lineStyle(),
                                    Qt::RoundCap));
                QPainterPath path;
                for (int bin = 0; bin < counts.size(); ++bin) {
                    const double value =
                        stack ? base[bin] + counts[bin] : counts[bin];
                    if (stack) base[bin] = value;
                    const QPointF screen =
                        at((edges[bin] + edges[bin + 1]) / 2.0, value);
                    if (bin == 0) path.moveTo(screen);
                    else path.lineTo(screen);
                }
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(path);
            }
        } else if (geom == QLatin1String("histogram")) {
            QString position = params.value(QStringLiteral("position")).toString();
            if (position.isEmpty())
                position = layerGroupCount > 1 ? QStringLiteral("stack")
                                               : QStringLiteral("identity");
            const bool stack = position == QLatin1String("stack") &&
                               layerGroupCount > 1;
            const bool fill = position == QLatin1String("fill");
            const bool dodge = position == QLatin1String("dodge") &&
                               layerGroupCount > 1;
            const double fillAlpha = params.contains(QStringLiteral("alpha"))
                ? std::clamp(alpha, 0.05, 1.0) : 0.75;
            QVector<double> edges;
            QVector<QVector<double>> countsByGroup(groupedLayer.size());
            for (int group = 0; group < groupedLayer.size(); ++group)
                histogramFor(groupedLayer[group], params, dataXMin, dataXMax, &edges,
                              &countsByGroup[group]);
            auto baseColor = [&](int group) {
                return fixedFill.isValid()
                    ? fixedFill
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
            };
            auto fillColor = [&](int group) {
                QColor color = baseColor(group);
                color.setAlphaF(fillAlpha);
                return color;
            };
            auto outlineColor = [&](int group) {
                return fixedColor.isValid() ? fixedColor
                                            : baseColor(group).darker(130);
            };
            auto drawHistogramBar = [&](double leftX, double rightX,
                                        double bottomY, double topY,
                                        const QColor& fill, const QColor& outline) {
                painter.setPen(QPen(outline, 0.8));
                painter.setBrush(fill);
                if (flip) {
                    const double v0 = mx(leftX);
                    const double v1 = mx(rightX);
                    const double h0 = my(bottomY);
                    const double h1 = my(topY);
                    painter.drawRect(
                        QRectF(QPointF(std::min(h0, h1), std::min(v0, v1)),
                               QPointF(std::max(h0, h1), std::max(v0, v1))));
                } else {
                    const double x0 = mx(leftX);
                    const double x1 = mx(rightX);
                    const double y0 = my(bottomY);
                    const double y1 = my(topY);
                    painter.drawRect(
                        QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                               QPointF(std::max(x0, x1), std::max(y0, y1))));
                }
            };
            for (int bin = 0; bin < edges.size() - 1; ++bin) {
                if (fill) {
                    double total = 0.0;
                    for (const QVector<double>& counts : countsByGroup)
                        total += counts.value(bin, 0.0);
                    if (total <= 0.0) continue;
                    double accumulator = 0.0;
                    for (int group = 0; group < countsByGroup.size(); ++group) {
                        const double count = countsByGroup[group].value(bin, 0.0);
                        if (count <= 0.0) continue;
                        const double bottom = accumulator / total;
                        const double top = (accumulator + count) / total;
                        drawHistogramBar(edges[bin], edges[bin + 1],
                                         bottom, top, fillColor(group),
                                         outlineColor(group));
                        accumulator += count;
                    }
                } else if (stack) {
                    double accumulator = 0.0;
                    for (int group = 0; group < countsByGroup.size(); ++group) {
                        const double count = countsByGroup[group].value(bin, 0.0);
                        if (count <= 0.0) continue;
                        drawHistogramBar(edges[bin], edges[bin + 1],
                                         accumulator, accumulator + count,
                                         fillColor(group), outlineColor(group));
                        accumulator += count;
                    }
                } else if (dodge) {
                    const int ng = std::max(1, int(countsByGroup.size()));
                    const double slot =
                        (edges[bin + 1] - edges[bin]) / ng;
                    for (int group = 0; group < countsByGroup.size(); ++group) {
                        const double count = countsByGroup[group].value(bin, 0.0);
                        if (count <= 0.0) continue;
                        const double left = edges[bin] + slot * group;
                        drawHistogramBar(left, left + slot, 0.0, count,
                                         fillColor(group), outlineColor(group));
                    }
                } else {
                    for (int group = 0; group < countsByGroup.size(); ++group) {
                        const double count = countsByGroup[group].value(bin, 0.0);
                        if (count <= 0.0) continue;
                        drawHistogramBar(edges[bin], edges[bin + 1], 0.0,
                                         count, fillColor(group),
                                         outlineColor(group));
                    }
                }
            }
        } else if (geom == QLatin1String("density_2d_filled")) {
            const int gridSize = std::clamp(
                params.value(QStringLiteral("bins")).toInt(50), 20, 120);
            const int bandCount = std::clamp(
                params.value(QStringLiteral("levels")).toInt(6), 2, 12);
            const double adjust = std::clamp(
                params.value(QStringLiteral("adjust")).toDouble(1.0),
                0.05, 10.0);
            const double alphaFill = std::clamp(
                params.value(QStringLiteral("alpha")).toDouble(0.75),
                0.05, 1.0);
            const double dx = (xMax - xMin) / gridSize;
            const double dy = (yMax - yMin) / gridSize;
            if (!(dx > 0.0) || !(dy > 0.0)) continue;
            const QJsonObject bandScale{
                {QStringLiteral("low"), QStringLiteral("#440154")},
                {QStringLiteral("mid"), QStringLiteral("#21918c")},
                {QStringLiteral("high"), QStringLiteral("#fde725")}};
            for (int group = 0; group < groupedLayer.size(); ++group) {
                const QVector<Point>& set = groupedLayer[group];
                if (set.size() < 3) continue;
                double meanX = 0.0, meanY = 0.0;
                for (const Point& point : set) {
                    meanX += point.x;
                    meanY += point.y;
                }
                meanX /= set.size();
                meanY /= set.size();
                double varX = 0.0, varY = 0.0;
                for (const Point& point : set) {
                    varX += (point.x - meanX) * (point.x - meanX);
                    varY += (point.y - meanY) * (point.y - meanY);
                }
                varX /= std::max(1, int(set.size()) - 1);
                varY /= std::max(1, int(set.size()) - 1);
                const double factor =
                    1.06 * std::pow(double(set.size()), -0.2) * adjust;
                double bx = std::sqrt(varX) * factor;
                double by = std::sqrt(varY) * factor;
                if (!(bx > 0.0)) bx = std::max(1e-9, (xMax - xMin) / 10.0);
                if (!(by > 0.0)) by = std::max(1e-9, (yMax - yMin) / 10.0);
                const int side = gridSize + 1;
                QVector<double> density(side * side, 0.0);
                double maximum = 0.0;
                const double norm =
                    1.0 / (2.0 * 3.14159265358979323846 * bx * by *
                           double(set.size()));
                for (int j = 0; j <= gridSize; ++j) {
                    const double gy = yMin + j * dy;
                    for (int i = 0; i <= gridSize; ++i) {
                        const double gx = xMin + i * dx;
                        double total = 0.0;
                        for (const Point& point : set) {
                            const double zx = (gx - point.x) / bx;
                            const double zy = (gy - point.y) / by;
                            total += std::exp(-0.5 * (zx * zx + zy * zy));
                        }
                        const double value = total * norm;
                        density[j * side + i] = value;
                        maximum = std::max(maximum, value);
                    }
                }
                if (!(maximum > 0.0)) continue;
                painter.setPen(Qt::NoPen);
                for (int j = 0; j < gridSize; ++j) {
                    for (int i = 0; i < gridSize; ++i) {
                        const double value = density[j * side + i];
                        if (value < maximum / bandCount) continue;
                        const int band = std::clamp(
                            int(value / maximum * bandCount), 1,
                            bandCount - 1);
                        QColor color = gradientColor(
                            double(band) / double(bandCount), 0.0, 1.0,
                            bandScale);
                        color.setAlphaF(alphaFill);
                        painter.setBrush(color);
                        const double x0 = xMin + i * dx;
                        const double y0 = yMin + j * dy;
                        const QPointF a = at(x0, y0);
                        const QPointF b = at(x0 + dx, y0 + dy);
                        painter.drawRect(
                            QRectF(QPointF(std::min(a.x(), b.x()),
                                           std::min(a.y(), b.y())),
                                   QPointF(std::max(a.x(), b.x()),
                                           std::max(a.y(), b.y()))));
                    }
                }
            }
        } else if (geom == QLatin1String("density_2d")) {
            const int gridSize = std::clamp(
                params.value(QStringLiteral("bins")).toInt(60), 20, 120);
            const int levelCount = std::clamp(
                params.value(QStringLiteral("levels")).toInt(5), 1, 12);
            const double adjust = std::clamp(
                params.value(QStringLiteral("adjust")).toDouble(1.0),
                0.05, 10.0);
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.2),
                0.5, 4.0);
            const double dx = (xMax - xMin) / gridSize;
            const double dy = (yMax - yMin) / gridSize;
            if (!(dx > 0.0) || !(dy > 0.0)) continue;
            for (int group = 0; group < groupedLayer.size(); ++group) {
                const QVector<Point>& set = groupedLayer[group];
                if (set.size() < 3) continue;
                double meanX = 0.0, meanY = 0.0;
                for (const Point& point : set) {
                    meanX += point.x;
                    meanY += point.y;
                }
                meanX /= set.size();
                meanY /= set.size();
                double varX = 0.0, varY = 0.0;
                for (const Point& point : set) {
                    varX += (point.x - meanX) * (point.x - meanX);
                    varY += (point.y - meanY) * (point.y - meanY);
                }
                varX /= std::max(1, int(set.size()) - 1);
                varY /= std::max(1, int(set.size()) - 1);
                const double factor =
                    1.06 * std::pow(double(set.size()), -0.2) * adjust;
                double bx = std::sqrt(varX) * factor;
                double by = std::sqrt(varY) * factor;
                if (!(bx > 0.0)) bx = std::max(1e-9, (xMax - xMin) / 10.0);
                if (!(by > 0.0)) by = std::max(1e-9, (yMax - yMin) / 10.0);
                const int side = gridSize + 1;
                QVector<double> density(side * side, 0.0);
                double maximum = 0.0;
                const double norm =
                    1.0 / (2.0 * 3.14159265358979323846 * bx * by *
                           double(set.size()));
                for (int j = 0; j <= gridSize; ++j) {
                    const double gy = yMin + j * dy;
                    for (int i = 0; i <= gridSize; ++i) {
                        const double gx = xMin + i * dx;
                        double total = 0.0;
                        for (const Point& point : set) {
                            const double zx = (gx - point.x) / bx;
                            const double zy = (gy - point.y) / by;
                            total += std::exp(-0.5 * (zx * zx + zy * zy));
                        }
                        const double value = total * norm;
                        density[j * side + i] = value;
                        maximum = std::max(maximum, value);
                    }
                }
                if (!(maximum > 0.0)) continue;
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color, width, lineStyle(),
                                    Qt::RoundCap));
                painter.setBrush(Qt::NoBrush);
                for (int levelIndex = 1; levelIndex <= levelCount;
                     ++levelIndex) {
                    const double level =
                        maximum * double(levelIndex) /
                        double(levelCount + 1);
                    QPainterPath path;
                    for (int j = 0; j < gridSize; ++j) {
                        for (int i = 0; i < gridSize; ++i) {
                            const double v00 = density[j * side + i];
                            const double v10 = density[j * side + i + 1];
                            const double v01 =
                                density[(j + 1) * side + i];
                            const double v11 =
                                density[(j + 1) * side + i + 1];
                            const double x0 = xMin + i * dx;
                            const double x1 = x0 + dx;
                            const double y0 = yMin + j * dy;
                            const double y1 = y0 + dy;
                            QVector<QPointF> crossings;
                            auto edge = [&](double a, double b,
                                            QPointF pa, QPointF pb) {
                                if ((a - level) * (b - level) < 0.0) {
                                    const double t =
                                        (level - a) / (b - a);
                                    crossings << QPointF(
                                        pa.x() + (pb.x() - pa.x()) * t,
                                        pa.y() + (pb.y() - pa.y()) * t);
                                }
                            };
                            edge(v00, v10, QPointF(x0, y0),
                                 QPointF(x1, y0));
                            edge(v10, v11, QPointF(x1, y0),
                                 QPointF(x1, y1));
                            edge(v11, v01, QPointF(x1, y1),
                                 QPointF(x0, y1));
                            edge(v01, v00, QPointF(x0, y1),
                                 QPointF(x0, y0));
                            for (int c = 0; c + 1 < crossings.size();
                                 c += 2) {
                                path.moveTo(at(crossings[c].x(),
                                               crossings[c].y()));
                                path.lineTo(at(crossings[c + 1].x(),
                                               crossings[c + 1].y()));
                            }
                        }
                    }
                    painter.drawPath(path);
                }
            }
        } else if (geom == QLatin1String("ecdf")) {
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.6),
                0.5, 6.0);
            for (int group = 0; group < groupedLayer.size(); ++group) {
                QVector<double> values;
                for (const Point& point : groupedLayer[group])
                    values << point.x;
                if (values.isEmpty()) continue;
                std::sort(values.begin(), values.end());
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color, width, lineStyle(),
                                    Qt::RoundCap));
                painter.setBrush(Qt::NoBrush);
                QPainterPath path;
                path.moveTo(at(values.first(), 0.0));
                for (int i = 0; i < values.size(); ++i) {
                    const double fraction =
                        double(i + 1) / double(values.size());
                    path.lineTo(at(values[i], fraction));
                    if (i + 1 < values.size())
                        path.lineTo(at(values[i + 1], fraction));
                }
                painter.drawPath(path);
            }
        } else if (geom == QLatin1String("density")) {
            const QString position =
                params.value(QStringLiteral("position")).toString();
            const bool stack = layerGroupCount > 1 &&
                               (position == QLatin1String("stack") ||
                                position == QLatin1String("fill"));
            const bool fillPosition = position == QLatin1String("fill");
            const double fillAlpha = params.contains(QStringLiteral("alpha"))
                ? std::clamp(alpha, 0.05, 1.0)
                : (stack ? 0.5 : 0.25);
            const double lineWidth = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.4),
                0.5, 4.0);
            QVector<QVector<double>> curvesX;
            QVector<QVector<double>> curvesY;
            curvesX.reserve(groupedLayer.size());
            curvesY.reserve(groupedLayer.size());
            QVector<double> totals;
            if (fillPosition) {
                for (const QVector<Point>& group : groupedLayer) {
                    QVector<double> curveX;
                    QVector<double> curveY;
                    densityFor(group, params, xMin, xMax, &curveX, &curveY);
                    if (totals.size() < curveY.size())
                        totals.resize(curveY.size());
                    for (int i = 0; i < curveY.size(); ++i)
                        totals[i] += curveY[i];
                    curvesX << curveX;
                    curvesY << curveY;
                }
            }
            QVector<double> base;
            for (int group = 0; group < groupedLayer.size(); ++group) {
                QVector<double> curveX;
                QVector<double> curveY;
                if (fillPosition) {
                    curveX = curvesX.value(group);
                    curveY = curvesY.value(group);
                } else {
                    densityFor(groupedLayer[group], params, xMin, xMax,
                               &curveX, &curveY);
                }
                if (curveX.isEmpty()) continue;
                QColor color = fixedColor.isValid()
                    ? fixedColor
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                QColor fill = fixedFill.isValid() ? fixedFill : color;
                fill.setAlphaF(fillAlpha);
                QPolygonF polygon;
                QPainterPath path;
                QPolygonF linePolygon;
                if (stack) {
                    if (base.size() < curveY.size()) base.resize(curveY.size());
                    QVector<double> high(curveY.size());
                    for (int i = 0; i < curveY.size(); ++i) {
                        double value = curveY[i];
                        if (fillPosition)
                            value = totals[i] > 0.0 ? value / totals[i]
                                                    : 0.0;
                        high[i] = base[i] + value;
                        base[i] = high[i];
                        linePolygon << at(curveX[i], high[i]);
                    }
                    polygon = linePolygon;
                    for (int i = curveY.size() - 1; i >= 0; --i)
                        polygon << at(curveX[i],
                                      high[i] -
                                          (fillPosition
                                               ? (totals[i] > 0.0
                                                      ? curveY[i] / totals[i]
                                                      : 0.0)
                                               : curveY[i]));
                    path.moveTo(linePolygon.first());
                    for (int i = 1; i < linePolygon.size(); ++i)
                        path.lineTo(linePolygon[i]);
                } else {
                    polygon << at(xMin, 0.0);
                    path.moveTo(at(curveX.first(), curveY.first()));
                    for (int i = 0; i < curveX.size(); ++i) {
                        polygon << at(curveX[i], curveY[i]);
                        if (i > 0) path.lineTo(at(curveX[i], curveY[i]));
                    }
                    polygon << at(xMax, 0.0);
                }
                painter.setPen(Qt::NoPen);
                painter.setBrush(fill);
                painter.drawPolygon(polygon);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(color, lineWidth));
                painter.drawPath(path);
            }
        } else if (geom == QLatin1String("rect")) {
            const double lineWidth = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(0.8),
                0.0, 4.0);
            for (const Point& point : points) {
                if (!point.hasXRange || !point.hasLo || !point.hasHi)
                    continue;
                QColor fill = fixedFill.isValid() ? fixedFill
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[(point.group < 0 ? 0 : point.group) %
                                     palette.size()]);
                fill.setAlphaF(std::clamp(alpha, 0.02, 1.0));
                const QColor outline = fixedColor.isValid()
                    ? fixedColor : fill.darker(115);
                painter.setPen(QPen(outline, lineWidth));
                painter.setBrush(fill);
                const QPointF a = at(point.xlo, point.lo);
                const QPointF b = at(point.xhi, point.hi);
                painter.drawRect(
                    QRectF(QPointF(std::min(a.x(), b.x()),
                                   std::min(a.y(), b.y())),
                           QPointF(std::max(a.x(), b.x()),
                                   std::max(a.y(), b.y()))));
            }
        } else if (geom == QLatin1String("spoke")) {
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.4),
                0.5, 6.0);
            const bool arrow =
                params.value(QStringLiteral("arrow")).toBool(false);
            const double arrowSize = std::clamp(
                params.value(QStringLiteral("arrow.size")).toDouble(9.0),
                2.0, 30.0);
            for (const Point& point : points) {
                if (!point.hasEnd) continue;
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color, width, lineStyle(),
                                    Qt::RoundCap));
                const QPointF start = at(point.x, point.y);
                const QPointF end = at(point.xend, point.yend);
                painter.drawLine(start, end);
                if (arrow)
                    drawArrowHead(painter, end, start, arrowSize, color);
            }
        } else if (geom == QLatin1String("segment")) {
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.4),
                0.5, 6.0);
            const bool arrow =
                params.value(QStringLiteral("arrow")).toBool(false);
            const double arrowSize = std::clamp(
                params.value(QStringLiteral("arrow.size")).toDouble(9.0),
                2.0, 30.0);
            for (const Point& point : points) {
                if (!point.hasEnd) continue;
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color, width, lineStyle(), Qt::RoundCap));
                const QPointF start = at(point.x, point.y);
                const QPointF end = at(point.xend, point.yend);
                painter.drawLine(start, end);
                if (arrow)
                    drawArrowHead(painter, end, start, arrowSize, color);
                const QString text = connectorLabel(point);
                if (!text.isEmpty()) {
                    const double t = std::clamp(
                        params.contains(QStringLiteral("label_pos"))
                            ? params.value(QStringLiteral("label_pos")).toDouble(0.5)
                            : params.value(QStringLiteral("label.pos")).toDouble(0.5),
                        0.0, 1.0);
                    const QPointF position = start + (end - start) * t;
                    double degrees = params.contains(
                                         QStringLiteral("angle"))
                        ? params.value(QStringLiteral("angle")).toDouble()
                        : readableAngle(
                              std::atan2(end.y() - start.y(),
                                         end.x() - start.x()) *
                              180.0 / 3.14159265358979323846);
                    drawLineLabel(text, position, degrees);
                }
            }
        } else if (geom == QLatin1String("curve")) {
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.4),
                0.5, 6.0);
            const double curvature = std::clamp(
                params.value(QStringLiteral("curvature")).toDouble(0.5),
                -1.0, 1.0);
            const bool arrow =
                params.value(QStringLiteral("arrow")).toBool(false);
            const double arrowSize = std::clamp(
                params.value(QStringLiteral("arrow.size")).toDouble(9.0),
                2.0, 30.0);
            for (const Point& point : points) {
                if (!point.hasEnd) continue;
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color, width, lineStyle(),
                                    Qt::RoundCap));
                painter.setBrush(Qt::NoBrush);
                const QPointF start = at(point.x, point.y);
                const QPointF end = at(point.xend, point.yend);
                const double dx = end.x() - start.x();
                const double dy = end.y() - start.y();
                const double length = std::hypot(dx, dy);
                QPointF control = (start + end) / 2.0;
                if (length > 0.0) {
                    const double nx = -dy / length;
                    const double ny = dx / length;
                    control += QPointF(nx, ny) *
                               (curvature * length * 0.5);
                }
                QPainterPath path;
                path.moveTo(start);
                path.quadTo(control, end);
                painter.drawPath(path);
                if (arrow)
                    drawArrowHead(painter, end, control, arrowSize, color);
                const QString text = connectorLabel(point);
                if (!text.isEmpty()) {
                    const double t = std::clamp(
                        params.contains(QStringLiteral("label_pos"))
                            ? params.value(QStringLiteral("label_pos")).toDouble(0.5)
                            : params.value(QStringLiteral("label.pos")).toDouble(0.5),
                        0.0, 1.0);
                    const QPointF position =
                        start * ((1 - t) * (1 - t)) +
                        control * (2 * (1 - t) * t) +
                        end * (t * t);
                    const QPointF tangent =
                        (control - start) * (2 * (1 - t)) +
                        (end - control) * (2 * t);
                    double degrees = params.contains(
                                         QStringLiteral("angle"))
                        ? params.value(QStringLiteral("angle")).toDouble()
                        : readableAngle(
                              std::atan2(tangent.y(), tangent.x()) *
                              180.0 / 3.14159265358979323846);
                    drawLineLabel(text, position, degrees);
                }
            }
        } else if (geom == QLatin1String("bin2d")) {
            if (layerIndex >= binGrids.size() || !haveBinCount) continue;
            const BinGrid& grid = binGrids[layerIndex];
            if (grid.nx <= 0 || grid.ny <= 0) continue;
            const double countLow = binCountMaximum > binCountMinimum
                ? binCountMinimum : 0.0;
            QVector<qint64> keys = grid.counts.keys().toVector();
            std::sort(keys.begin(), keys.end());
            for (qint64 key : keys) {
                const double count = grid.counts.value(key);
                if (!(count > 0.0)) continue;
                const int ix = int(key % 100000);
                const int iy = int(key / 100000);
                const double x0 = xMin + ix * grid.wx;
                const double x1 = x0 + grid.wx;
                const double y0 = yMin + iy * grid.wy;
                const double y1 = y0 + grid.wy;
                QColor color = gradientColor(
                    count, countLow, binCountMaximum, binColorScale);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color.darker(115), 0.5));
                painter.setBrush(color);
                const double sx0 = mx(x0);
                const double sx1 = mx(x1);
                const double sy0 = my(y0);
                const double sy1 = my(y1);
                painter.drawRect(
                    QRectF(QPointF(std::min(sx0, sx1),
                                   std::min(sy0, sy1)),
                           QPointF(std::max(sx0, sx1),
                                   std::max(sy0, sy1))));
            }
        } else if (geom == QLatin1String("hex")) {
            if (layerIndex >= hexGrids.size() || !haveBinCount) continue;
            const HexGrid& grid = hexGrids[layerIndex];
            if (grid.counts.isEmpty()) continue;
            const double countLow = binCountMaximum > binCountMinimum
                ? binCountMinimum : 0.0;
            const double dx = 1.5 * grid.radius;
            const double dy = std::sqrt(3.0) * grid.radius;
            QVector<qint64> keys = grid.counts.keys().toVector();
            std::sort(keys.begin(), keys.end());
            for (qint64 key : keys) {
                const double count = grid.counts.value(key);
                if (!(count > 0.0)) continue;
                const int cx = int(key % 100000) - 50000;
                const int cy = int(key / 100000) - 50000;
                const double offset =
                    (std::abs(cx) % 2) != 0 ? 0.5 : 0.0;
                const double centerX = xMin + cx * dx;
                const double centerY = yMin + (cy + offset) * dy;
                QPolygonF polygon;
                for (int k = 0; k < 6; ++k) {
                    const double angle =
                        k * 3.14159265358979323846 / 3.0;
                    polygon << at(centerX +
                                      grid.radius * std::cos(angle),
                                  centerY +
                                      grid.radius * std::sin(angle));
                }
                QColor color = gradientColor(
                    count, countLow, binCountMaximum, binColorScale);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                painter.setPen(QPen(color.darker(115), 0.5));
                painter.setBrush(color);
                painter.drawPolygon(polygon);
            }
        } else if (geom == QLatin1String("tile")) {
            double tileW = params.value(QStringLiteral("width")).toDouble(0.0);
            double tileH = params.value(QStringLiteral("height")).toDouble(0.0);
            if (!(tileW > 0.0))
                tileW = categoricalX ? 1.0 : axisStepFor(false) * 0.9;
            if (!(tileH > 0.0))
                tileH = categoricalY ? 1.0 : axisStepFor(true) * 0.9;
            const double tileAlpha = params.contains(QStringLiteral("alpha"))
                ? std::clamp(alpha, 0.05, 1.0) : 1.0;
            for (const Point& point : points) {
                QColor color = fixedFill.isValid() ? fixedFill
                                                   : colorOf(point.index);
                color.setAlphaF(tileAlpha);
                const QColor outline = fixedColor.isValid()
                    ? fixedColor : color.darker(115);
                painter.setPen(QPen(outline, 0.5));
                painter.setBrush(color);
                if (flip) {
                    const double v0 = mx(point.x - tileW / 2.0);
                    const double v1 = mx(point.x + tileW / 2.0);
                    const double h0 = my(point.y - tileH / 2.0);
                    const double h1 = my(point.y + tileH / 2.0);
                    painter.drawRect(
                        QRectF(QPointF(std::min(h0, h1), std::min(v0, v1)),
                               QPointF(std::max(h0, h1), std::max(v0, v1))));
                } else {
                    const double x0 = mx(point.x - tileW / 2.0);
                    const double x1 = mx(point.x + tileW / 2.0);
                    const double y0 = my(point.y - tileH / 2.0);
                    const double y1 = my(point.y + tileH / 2.0);
                    painter.drawRect(
                        QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                               QPointF(std::max(x0, x1), std::max(y0, y1))));
                }
            }
        } else if (geom == QLatin1String("summary")) {
            const QString method = params.contains(QStringLiteral("fun"))
                ? params.value(QStringLiteral("fun")).toString()
                : params.value(QStringLiteral("method")).toString();
            const QString error =
                params.value(QStringLiteral("error")).toString();
            const QString minMethod =
                params.value(QStringLiteral("fun.min")).toString();
            const QString maxMethod =
                params.value(QStringLiteral("fun.max")).toString();
            const double configured =
                params.value(QStringLiteral("width")).toDouble(0.0);
            double baseWidth = configured;
            if (!(baseWidth > 0.0)) {
                if (categoricalX) {
                    baseWidth = 0.8;
                } else {
                    const double step = axisStepFor(false);
                    baseWidth = step > 0.0 ? step * 0.6
                                           : (xMax - xMin) / 20.0;
                }
            }
            baseWidth = std::clamp(baseWidth, (xMax - xMin) / 200.0,
                                   (xMax - xMin) / 3.0);
            std::map<std::pair<double, int>, QVector<double>> samples;
            for (const Point& point : points)
                samples[{point.x, groupOf(point.index)}] << point.y;
            std::map<double, std::set<int>> xGroups;
            for (const Point& point : points)
                xGroups[point.x].insert(groupOf(point.index));
            const bool dodge = layerGroupCount > 1 &&
                params.value(QStringLiteral("position")).toString() !=
                    QLatin1String("identity");
            const double size = std::clamp(
                params.value(QStringLiteral("size")).toDouble(4.0), 1.0,
                12.0);
            const double lineWidth = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.4),
                0.5, 4.0);
            for (const auto& entry : samples) {
                double center = 0.0, low = 0.0, high = 0.0;
                if (!summaryStats(entry.second, method, error, minMethod,
                                  maxMethod, &center, &low, &high))
                    continue;
                const double x = entry.first.first;
                const int group = entry.first.second;
                double slot = baseWidth;
                double centerX = x;
                if (dodge) {
                    const std::set<int>& set = xGroups[x];
                    const int count = int(set.size());
                    const int position = int(std::distance(
                        set.begin(), set.find(group)));
                    slot = baseWidth / std::max(1, count);
                    centerX = x + (position - (count - 1) / 2.0) * slot;
                }
                QColor color = fixed.isValid() ? fixed
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
                const double cap =
                    std::max((xMax - xMin) / 200.0, slot * 0.35);
                painter.setPen(QPen(color, lineWidth, lineStyle(),
                                    Qt::RoundCap));
                painter.setBrush(Qt::NoBrush);
                painter.drawLine(at(centerX, low), at(centerX, high));
                painter.drawLine(at(centerX - cap, low),
                                 at(centerX + cap, low));
                painter.drawLine(at(centerX - cap, high),
                                 at(centerX + cap, high));
                painter.setPen(QPen(color.darker(125), 0.8));
                painter.setBrush(color);
                painter.drawEllipse(at(centerX, center), size / 2.0,
                                    size / 2.0);
            }
        } else if (geom == QLatin1String("boxplot") ||
                   geom == QLatin1String("violin")) {
            const bool violin = geom == QLatin1String("violin");
            const double configured =
                params.value(QStringLiteral("width")).toDouble(0.0);
            double baseWidth = configured;
            if (!(baseWidth > 0.0)) {
                if (categoricalX) {
                    baseWidth = 0.8;
                } else {
                    QVector<double> xs;
                    for (const Point& point : points) xs << point.x;
                    std::sort(xs.begin(), xs.end());
                    double step = 0.0;
                    for (int i = 1; i < xs.size(); ++i) {
                        const double delta = xs[i] - xs[i - 1];
                        if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
                    }
                    baseWidth = step > 0.0 ? step * 0.7
                                           : (xMax - xMin) / 20.0;
                }
            }
            baseWidth = std::clamp(baseWidth, (xMax - xMin) / 200.0,
                                   (xMax - xMin) / 3.0);

            std::map<std::pair<double, int>, QVector<double>> samples;
            for (const Point& point : points)
                samples[{point.x, groupOf(point.index)}] << point.y;
            std::map<double, std::set<int>> xGroups;
            for (const Point& point : points)
                xGroups[point.x].insert(groupOf(point.index));
            const bool dodge = layerGroupCount > 1 &&
                params.value(QStringLiteral("position")).toString() !=
                    QLatin1String("identity");
            const bool notch = params.value(QStringLiteral("notch")).toBool(false);
            const bool varwidth =
                params.value(QStringLiteral("varwidth")).toBool(false);
            double maxSqrt = 0.0;
            if (varwidth) {
                for (const auto& sample : samples)
                    maxSqrt = std::max(maxSqrt,
                                       std::sqrt(double(sample.second.size())));
            }

            auto quantile = [](const QVector<double>& sorted, double p) {
                if (sorted.isEmpty()) return 0.0;
                const double position = (sorted.size() - 1) * p;
                const int lower = int(std::floor(position));
                const int upper = int(std::ceil(position));
                return sorted[lower] +
                       (sorted[upper] - sorted[lower]) * (position - lower);
            };
            for (auto& entry : samples) {
                QVector<double> values = entry.second;
                std::sort(values.begin(), values.end());
                if (values.isEmpty()) continue;
                if (violin && values.size() < 2) continue;
                const double x = entry.first.first;
                const int group = entry.first.second;
                double slot = baseWidth;
                double center = x;
                if (dodge) {
                    const std::set<int>& set = xGroups[x];
                    const int count = int(set.size());
                    const int position = int(std::distance(set.begin(),
                                                           set.find(group)));
                    slot = baseWidth / std::max(1, count);
                    center = x + (position - (count - 1) / 2.0) * slot;
                }
                if (!violin && varwidth && maxSqrt > 0.0)
                    slot *= std::sqrt(double(values.size())) / maxSqrt;
                QColor fill = fixedFill.isValid()
                    ? fixedFill
                    : (continuousColor
                           ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                           colorMinimum, colorMaximum, scale)
                           : palette[group % palette.size()]);
                const QColor outline = fixedColor.isValid()
                    ? fixedColor : fill.darker(135);
                const double lineWidth = std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.0),
                    0.5, 4.0);
                const double fillAlpha = params.contains(QStringLiteral("alpha"))
                    ? std::clamp(alpha, 0.05, 1.0)
                    : (violin ? 0.45 : 0.6);
                fill.setAlphaF(fillAlpha);
                if (!violin) {
                    const double q1 = quantile(values, 0.25);
                    const double median = quantile(values, 0.5);
                    const double q3 = quantile(values, 0.75);
                    const double iqr = q3 - q1;
                    const double coef = std::max(
                        0.0,
                        params.value(QStringLiteral("coef")).toDouble(1.5));
                    const double lowFence = q1 - coef * iqr;
                    const double highFence = q3 + coef * iqr;
                    double whiskerLow = values.first();
                    double whiskerHigh = values.last();
                    for (double value : values)
                        if (value >= lowFence) { whiskerLow = value; break; }
                    for (int i = values.size() - 1; i >= 0; --i)
                        if (values[i] <= highFence) { whiskerHigh = values[i]; break; }
                    const double notchHalf = notch && iqr > 0.0
                        ? std::min(1.58 * iqr /
                                       std::sqrt(double(values.size())),
                                   iqr / 2.0)
                        : 0.0;
                    const bool notched = notchHalf > 0.0;
                    painter.setPen(QPen(outline, lineWidth));
                    painter.setBrush(fill);
                    if (flip) {
                        const double v0 = mx(center - slot / 2.0);
                        const double v1 = mx(center + slot / 2.0);
                        const double h0 = my(q1);
                        const double h1 = my(q3);
                        const double top = std::min(v0, v1);
                        const double bottom = std::max(v0, v1);
                        const double left = std::min(h0, h1);
                        const double right = std::max(h0, h1);
                        if (notched) {
                            const double middle = mx(center);
                            const double medianX = my(median);
                            const double notchLow = my(median - notchHalf);
                            const double notchHigh = my(median + notchHalf);
                            QPolygonF polygon;
                            polygon << QPointF(left, top)
                                    << QPointF(notchLow, top)
                                    << QPointF(medianX, middle)
                                    << QPointF(notchHigh, top)
                                    << QPointF(right, top)
                                    << QPointF(right, bottom)
                                    << QPointF(notchHigh, bottom)
                                    << QPointF(medianX, middle)
                                    << QPointF(notchLow, bottom)
                                    << QPointF(left, bottom);
                            painter.drawPolygon(polygon);
                        } else {
                            painter.drawRect(QRectF(QPointF(left, top),
                                                    QPointF(right, bottom)));
                        }
                        painter.drawLine(QPointF(my(median), top),
                                         QPointF(my(median), bottom));
                        const double middle = mx(center);
                        const double cap = (bottom - top) / 4.0;
                        painter.drawLine(QPointF(my(q3), middle),
                                         QPointF(my(whiskerHigh), middle));
                        painter.drawLine(QPointF(my(q1), middle),
                                         QPointF(my(whiskerLow), middle));
                        painter.drawLine(QPointF(my(whiskerHigh), middle - cap),
                                         QPointF(my(whiskerHigh), middle + cap));
                        painter.drawLine(QPointF(my(whiskerLow), middle - cap),
                                         QPointF(my(whiskerLow), middle + cap));
                        painter.setBrush(outline);
                        painter.setPen(QPen(outline, 0.8));
                        for (double value : values) {
                            if (value >= lowFence && value <= highFence) continue;
                            painter.drawEllipse(QPointF(my(value), middle),
                                                2.2, 2.2);
                        }
                    } else {
                        const double left = mx(center - slot / 2.0);
                        const double right = mx(center + slot / 2.0);
                        const double top = my(q3);
                        const double bottom = my(q1);
                        if (notched) {
                            const double middle = mx(center);
                            const double medianY = my(median);
                            const double notchLow = my(median - notchHalf);
                            const double notchHigh = my(median + notchHalf);
                            QPolygonF polygon;
                            polygon << QPointF(left, bottom)
                                    << QPointF(left, notchLow)
                                    << QPointF(middle, medianY)
                                    << QPointF(left, notchHigh)
                                    << QPointF(left, top)
                                    << QPointF(right, top)
                                    << QPointF(right, notchHigh)
                                    << QPointF(middle, medianY)
                                    << QPointF(right, notchLow)
                                    << QPointF(right, bottom);
                            painter.drawPolygon(polygon);
                        } else {
                            painter.drawRect(
                                QRectF(QPointF(left, std::min(top, bottom)),
                                       QPointF(right, std::max(top, bottom))));
                        }
                        painter.drawLine(QPointF(left, my(median)),
                                         QPointF(right, my(median)));
                        const double middle = mx(center);
                        const double cap = (right - left) / 4.0;
                        painter.drawLine(QPointF(middle, my(q3)),
                                         QPointF(middle, my(whiskerHigh)));
                        painter.drawLine(QPointF(middle, my(q1)),
                                         QPointF(middle, my(whiskerLow)));
                        painter.drawLine(QPointF(middle - cap, my(whiskerHigh)),
                                         QPointF(middle + cap, my(whiskerHigh)));
                        painter.drawLine(QPointF(middle - cap, my(whiskerLow)),
                                         QPointF(middle + cap, my(whiskerLow)));
                        const double outlierSize = std::clamp(
                            params.value(QStringLiteral("outlier.size"))
                                .toDouble(2.2),
                            1.0, 6.0);
                        const QColor outlierColor(
                            params.value(QStringLiteral("outlier.color"))
                                .toString());
                        const QColor dot = outlierColor.isValid()
                            ? outlierColor : outline;
                        painter.setBrush(dot);
                        painter.setPen(QPen(dot.darker(120), 0.8));
                        for (double value : values) {
                            if (value >= lowFence && value <= highFence) continue;
                            painter.drawEllipse(QPointF(middle, my(value)),
                                                outlierSize, outlierSize);
                        }
                    }
                } else {
                    double sum = 0.0;
                    for (double value : values) sum += value;
                    const double mean = sum / values.size();
                    double variance = 0.0;
                    for (double value : values)
                        variance += (value - mean) * (value - mean);
                    variance /= std::max(1, int(values.size()) - 1);
                    double bandwidth = 1.06 * std::sqrt(variance) *
                                       std::pow(double(values.size()), -0.2);
                    if (!(bandwidth > 0.0))
                        bandwidth = std::max(
                            1e-9, (values.last() - values.first()) / 5.0);
                    bandwidth *= std::clamp(
                        params.value(QStringLiteral("adjust"))
                            .toDouble(1.0),
                        0.05, 10.0);
                    double low = values.first() - 2.0 * bandwidth;
                    double high = values.last() + 2.0 * bandwidth;
                    if (low == high) { low -= 1.0; high += 1.0; }
                    const int steps = 64;
                    QVector<double> density(steps + 1);
                    double maximum = 0.0;
                    for (int i = 0; i <= steps; ++i) {
                        const double y = low + (high - low) * i / steps;
                        double total = 0.0;
                        for (double value : values) {
                            const double z = (y - value) / bandwidth;
                            total += std::exp(-0.5 * z * z);
                        }
                        density[i] = total /
                            (values.size() * bandwidth * 2.50662827463);
                        maximum = std::max(maximum, density[i]);
                    }
                    if (maximum <= 0.0) continue;
                    const double centerPx = mx(center);
                    const double half = std::abs(mx(center + slot / 2.0) -
                                                 centerPx);
                    QPolygonF polygon;
                    for (int i = 0; i <= steps; ++i) {
                        const double y = low + (high - low) * i / steps;
                        const double offset = half * density[i] / maximum;
                        polygon << (flip
                            ? QPointF(my(y), centerPx + offset)
                            : QPointF(centerPx + offset, my(y)));
                    }
                    for (int i = steps; i >= 0; --i) {
                        const double y = low + (high - low) * i / steps;
                        const double offset = half * density[i] / maximum;
                        polygon << (flip
                            ? QPointF(my(y), centerPx - offset)
                            : QPointF(centerPx - offset, my(y)));
                    }
                    painter.setPen(QPen(outline, lineWidth));
                    painter.setBrush(fill);
                    painter.drawPolygon(polygon);
                }
            }
        } else if (geom == QLatin1String("errorbar")) {
            const double width = std::clamp(
                params.value(QStringLiteral("width")).toDouble(5.0), 1.0, 16.0);
            for (const Point& point : points) {
                if (!point.hasLo || !point.hasHi) continue;
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                painter.setPen(QPen(color, std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.2), 0.5, 4.0),
                    lineStyle()));
                const QPointF top = at(point.x, point.hi);
                const QPointF bottom = at(point.x, point.lo);
                painter.drawLine(top, bottom);
                if (flip) {
                    painter.drawLine(QPointF(top.x(), top.y() - width),
                                     QPointF(top.x(), top.y() + width));
                    painter.drawLine(QPointF(bottom.x(), bottom.y() - width),
                                     QPointF(bottom.x(), bottom.y() + width));
                } else {
                    painter.drawLine(QPointF(top.x() - width, top.y()),
                                     QPointF(top.x() + width, top.y()));
                    painter.drawLine(QPointF(bottom.x() - width, bottom.y()),
                                     QPointF(bottom.x() + width, bottom.y()));
                }
            }
        } else if (geom == QLatin1String("rug")) {
            const QString sides =
                params.value(QStringLiteral("sides")).toString().isEmpty()
                    ? QStringLiteral("bl")
                    : params.value(QStringLiteral("sides")).toString();
            const double length = std::clamp(
                params.value(QStringLiteral("length")).toDouble(0.03),
                0.005, 0.2);
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.0),
                0.5, 3.0);
            const bool bottom = sides.contains(QLatin1Char('b'));
            const bool left = sides.contains(QLatin1Char('l'));
            const bool top = sides.contains(QLatin1Char('t'));
            const bool rightSide = sides.contains(QLatin1Char('r'));
            for (const Point& point : points) {
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                color.setAlphaF(std::clamp(alpha, 0.02, 1.0));
                painter.setPen(QPen(color, width));
                const double alongX = mx(point.x);
                const double alongY = my(point.y);
                auto horizontalTick = [&](double position, bool fromLeft,
                                          bool fromRight) {
                    if (fromLeft)
                        painter.drawLine(
                            QPointF(plot.left(), position),
                            QPointF(plot.left() + length * plot.width(),
                                    position));
                    if (fromRight)
                        painter.drawLine(
                            QPointF(plot.right(), position),
                            QPointF(plot.right() - length * plot.width(),
                                    position));
                };
                auto verticalTick = [&](double position, bool fromBottom,
                                        bool fromTop) {
                    if (fromBottom)
                        painter.drawLine(
                            QPointF(position, plot.bottom()),
                            QPointF(position,
                                    plot.bottom() - length * plot.height()));
                    if (fromTop)
                        painter.drawLine(
                            QPointF(position, plot.top()),
                            QPointF(position,
                                    plot.top() + length * plot.height()));
                };
                if (flip) {
                    horizontalTick(alongX, left, rightSide);
                    verticalTick(alongY, bottom, top);
                } else {
                    verticalTick(alongX, bottom, top);
                    horizontalTick(alongY, left, rightSide);
                }
            }
        } else if (geom == QLatin1String("linerange") ||
                   geom == QLatin1String("pointrange")) {
            const bool drawPoint =
                geom == QLatin1String("pointrange");
            const double width = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.4),
                0.5, 4.0);
            const double size = std::clamp(
                params.value(QStringLiteral("size")).toDouble(5.0), 1.0,
                14.0);
            for (const Point& point : points) {
                if (!point.hasLo || !point.hasHi) continue;
                QColor color = fixed.isValid() ? fixed : colorOf(point.index);
                painter.setPen(QPen(color, width, lineStyle(),
                                    Qt::RoundCap));
                painter.setBrush(Qt::NoBrush);
                painter.drawLine(at(point.x, point.lo),
                                 at(point.x, point.hi));
                if (drawPoint) {
                    painter.setPen(QPen(color.darker(125), 0.8));
                    painter.setBrush(color);
                    painter.drawEllipse(at(point.x, point.y),
                                        size / 2.0, size / 2.0);
                }
            }
        } else if (geom == QLatin1String("abline")) {
            const double slope =
                params.value(QStringLiteral("slope")).toDouble(1.0);
            const double intercept =
                params.value(QStringLiteral("intercept")).toDouble(0.0);
            QColor color = fixed.isValid() ? fixed : palette[0];
            painter.setPen(QPen(color, std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.2),
                0.5, 4.0), lineStyle()));
            QPainterPath path;
            bool started = false;
            for (int i = 0; i <= 64; ++i) {
                const double xValue = xMin + (xMax - xMin) * i / 64.0;
                const double dataX = untransform(xValue, xTransKind);
                const double dataY = intercept + slope * dataX;
                if (yTransKind == 1 && dataY <= 0.0) {
                    started = false;
                    continue;
                }
                const QPointF screen = at(xValue, transform(dataY, yTransKind));
                if (!started) {
                    path.moveTo(screen);
                    started = true;
                } else {
                    path.lineTo(screen);
                }
            }
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
            const QString text =
                params.value(QStringLiteral("label")).toString();
            if (!text.isEmpty()) {
                const double labelX = params.contains(
                                          QStringLiteral("label_x"))
                    ? params.value(QStringLiteral("label_x")).toDouble()
                    : untransform((xMin + xMax) / 2.0, xTransKind);
                const double labelY = intercept + slope * labelX;
                if (!(yTransKind == 1 && labelY <= 0.0) &&
                    labelX >= untransform(xMin, xTransKind) &&
                    labelX <= untransform(xMax, xTransKind)) {
                    const double x0 = untransform(xMin, xTransKind);
                    const double x1 = untransform(xMax, xTransKind);
                    const double y0 = intercept + slope * x0;
                    const double y1 = intercept + slope * x1;
                    double degrees = params.contains(
                                         QStringLiteral("angle"))
                        ? params.value(QStringLiteral("angle")).toDouble()
                        : readableAngle(
                              std::atan2(
                                  at(transform(x1, xTransKind),
                                     transform(y1, yTransKind)).y() -
                                      at(transform(x0, xTransKind),
                                         transform(y0, yTransKind)).y(),
                                  at(transform(x1, xTransKind),
                                     transform(y1, yTransKind)).x() -
                                      at(transform(x0, xTransKind),
                                         transform(y0, yTransKind)).x()) *
                              180.0 / 3.14159265358979323846);
                    drawLineLabel(text,
                                  at(transform(labelX, xTransKind),
                                     transform(labelY, yTransKind)),
                                  degrees);
                }
            }
        } else if (geom == QLatin1String("hline") || geom == QLatin1String("vline")) {
            const bool horizontal = geom == QLatin1String("hline");
            const double raw = horizontal
                ? params.value(QStringLiteral("yintercept")).toDouble()
                : params.value(QStringLiteral("xintercept")).toDouble();
            if ((horizontal ? yTransKind : xTransKind) == 1 && raw <= 0.0) continue;
            const double value = transform(raw, horizontal ? yTransKind : xTransKind);
            QColor color = fixed.isValid() ? fixed : palette[0];
            painter.setPen(QPen(color, std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(1.2), 0.5, 4.0),
                lineStyle()));
            if (flip) {
                if (horizontal)
                    painter.drawLine(QPointF(my(value), plot.top()),
                                     QPointF(my(value), plot.bottom()));
                else
                    painter.drawLine(QPointF(plot.left(), mx(value)),
                                     QPointF(plot.right(), mx(value)));
            } else if (horizontal) {
                painter.drawLine(QPointF(plot.left(), my(value)),
                                 QPointF(plot.right(), my(value)));
            } else {
                painter.drawLine(QPointF(mx(value), plot.top()),
                                 QPointF(mx(value), plot.bottom()));
            }
        } else if (geom == QLatin1String("text") ||
                   geom == QLatin1String("label")) {
            const bool boxed = geom == QLatin1String("label");
            QFont textFont = font;
            textFont.setPointSizeF(std::clamp(
                params.value(QStringLiteral("size")).toDouble(9.0), 6.0, 24.0));
            painter.setFont(textFont);
            const QFontMetrics textMetrics(textFont);
            const QColor background = surfaceDark
                ? QColor("#1e1e1e") : QColor("#ffffff");
            const QColor labelFill =
                fixedFill.isValid() ? fixedFill : background;
            const double labelPadding = std::clamp(
                params.value(QStringLiteral("label.padding")).toDouble(4.0),
                0.0, 20.0);
            const double labelRadius = std::clamp(
                params.value(QStringLiteral("label.radius")).toDouble(3.0),
                0.0, 12.0);
            const double labelBorder = std::clamp(
                params.value(QStringLiteral("linewidth")).toDouble(0.8),
                0.0, 4.0);
            QString position =
                params.value(QStringLiteral("position")).toString();
            const QString stat =
                params.value(QStringLiteral("stat")).toString().toLower();
            const bool fillPosition = position == QLatin1String("fill");
            const bool stackPosition =
                position == QLatin1String("stack") || fillPosition;
            const bool dodgePosition =
                position == QLatin1String("dodge");
            const bool percent = stat == QLatin1String("percent") ||
                                 fillPosition;
            const bool count = stat == QLatin1String("count");
            QHash<double, double> positiveTotal;
            QHash<double, double> negativeTotal;
            if (percent) {
                for (const Point& point : points) {
                    if (point.y >= 0.0) positiveTotal[point.x] += point.y;
                    else negativeTotal[point.x] += -point.y;
                }
            }
            std::map<std::pair<double, int>, int> counts;
            if (count) {
                for (const Point& point : points)
                    counts[{point.x, groupOf(point.index)}] += 1;
            }
            auto valueOf = [&](const Point& point) {
                if (count && yName.isEmpty())
                    return double(counts[{point.x, groupOf(point.index)}]);
                return point.y;
            };
            QHash<double, double> countTotals;
            if (count && yName.isEmpty()) {
                for (const Point& point : points)
                    countTotals[point.x] += valueOf(point);
            }
            std::map<double, std::set<int>> xGroups;
            if (dodgePosition)
                for (const Point& point : points)
                    xGroups[point.x].insert(groupOf(point.index));
            double labelWidth = 0.0;
            if (dodgePosition) {
                QVector<double> xs;
                for (const Point& point : points) xs << point.x;
                std::sort(xs.begin(), xs.end());
                for (int i = 1; i < xs.size(); ++i) {
                    const double delta = xs[i] - xs[i - 1];
                    if (delta > 0.0 &&
                        (labelWidth == 0.0 || delta < labelWidth))
                        labelWidth = delta;
                }
                if (!(labelWidth > 0.0))
                    labelWidth = (xMax - xMin) / 20.0;
                labelWidth *= 0.8;
            }
            auto drawLabel = [&](const Point& point, double x, double y,
                                 double value, double total) {
                QString label = labelOf(point.index);
                if (label.isEmpty())
                    label = params.value(QStringLiteral("label")).toString();
                if (label.isEmpty()) {
                    if (count) {
                        label = QString::number(
                            counts[{point.x, groupOf(point.index)}]);
                    } else if (percent) {
                        const double share =
                            total > 0.0 ? 100.0 * value / total : 0.0;
                        label = QString::number(share, 'f', 1) +
                                QLatin1Char('%');
                    } else {
                        label = format(point.y, yMax - yMin);
                    }
                }
                QColor color = boxed
                    ? (fixedColor.isValid() ? fixedColor
                                            : colorOf(point.index))
                    : (fixed.isValid() ? fixed : colorOf(point.index));
                const double nudgeX =
                    params.value(QStringLiteral("nudge_x")).toDouble(4.0);
                const double nudgeY =
                    params.value(QStringLiteral("nudge_y")).toDouble(-4.0);
                const double angle =
                    params.value(QStringLiteral("angle")).toDouble(0.0);
                const QString hjust =
                    params.value(QStringLiteral("hjust")).toString().toLower();
                const QString vjust =
                    params.value(QStringLiteral("vjust")).toString().toLower();
                const QRectF bounds = textMetrics.boundingRect(label);
                double shiftX = 0.0;
                if (hjust == QLatin1String("center"))
                    shiftX = -bounds.width() / 2.0;
                else if (hjust == QLatin1String("right"))
                    shiftX = -bounds.width();
                double baselineY = 0.0;
                if (vjust == QLatin1String("top"))
                    baselineY = textMetrics.ascent();
                else if (vjust == QLatin1String("middle"))
                    baselineY = textMetrics.ascent() - bounds.height() / 2.0;
                else if (vjust == QLatin1String("bottom"))
                    baselineY = -textMetrics.descent();
                const QPointF anchor = at(x, y) + QPointF(nudgeX, nudgeY);
                if (boxed && angle == 0.0) {
                    QRectF box = bounds;
                    box.adjust(-labelPadding, -labelPadding / 2.0,
                               labelPadding, labelPadding / 2.0);
                    box.moveCenter(anchor + QPointF(shiftX, baselineY));
                    const QRectF limits = plot.adjusted(1, 1, -1, -1);
                    if (box.width() <= limits.width()) {
                        if (box.left() < limits.left())
                            box.translate(limits.left() - box.left(), 0.0);
                        else if (box.right() > limits.right())
                            box.translate(
                                limits.right() - box.right(), 0.0);
                    }
                    if (box.height() <= limits.height()) {
                        if (box.top() < limits.top())
                            box.translate(0.0, limits.top() - box.top());
                        else if (box.bottom() > limits.bottom())
                            box.translate(
                                0.0, limits.bottom() - box.bottom());
                    }
                    painter.setPen(QPen(color, labelBorder));
                    painter.setBrush(labelFill);
                    painter.drawRoundedRect(box, labelRadius, labelRadius);
                    painter.setPen(color);
                    painter.drawText(box, Qt::AlignCenter, label);
                } else {
                    painter.save();
                    painter.translate(anchor);
                    painter.rotate(angle);
                    if (boxed) {
                        QRectF box = bounds;
                        box.adjust(-labelPadding, -labelPadding / 2.0,
                                   labelPadding, labelPadding / 2.0);
                        box.moveCenter(QPointF(shiftX, baselineY));
                        painter.setPen(QPen(color, labelBorder));
                        painter.setBrush(labelFill);
                        painter.drawRoundedRect(box, labelRadius,
                                                labelRadius);
                        painter.setPen(color);
                        painter.drawText(box, Qt::AlignCenter, label);
                    } else {
                        painter.setPen(color);
                        painter.drawText(QPointF(shiftX, baselineY), label);
                    }
                    painter.restore();
                }
            };
            if (stackPosition) {
                QHash<double, double> positiveBase;
                QHash<double, double> negativeBase;
                for (int group = 0; group < layerGroupCount; ++group) {
                    for (const Point& point : points) {
                        if (groupOf(point.index) != group) continue;
                        double value = valueOf(point);
                        double total = 1.0;
                        if (percent) {
                            total = countTotals.contains(point.x)
                                ? countTotals.value(point.x)
                                : (value >= 0.0
                                       ? positiveTotal.value(point.x)
                                       : negativeTotal.value(point.x));
                            value = total > 0.0 ? value / total : 0.0;
                        }
                        double low = 0.0;
                        double high = 0.0;
                        if (value >= 0.0) {
                            low = positiveBase.value(point.x);
                            high = low + value;
                            positiveBase[point.x] = high;
                        } else {
                            high = negativeBase.value(point.x);
                            low = high + value;
                            negativeBase[point.x] = low;
                        }
                        drawLabel(point, point.x, (low + high) / 2.0,
                                  point.y, total);
                    }
                }
            } else {
                for (const Point& point : points) {
                    double x = point.x;
                    if (dodgePosition) {
                        const std::set<int>& set = xGroups[point.x];
                        const int count = int(set.size());
                        const int index = int(std::distance(
                            set.begin(), set.find(groupOf(point.index))));
                        const double slot =
                            labelWidth / std::max(1, count);
                        x += (index - (count - 1) / 2.0) * slot;
                    }
                    const double pointValue = valueOf(point);
                    double total = 1.0;
                    if (percent)
                        total = countTotals.contains(point.x)
                            ? countTotals.value(point.x)
                            : (pointValue >= 0.0
                                   ? positiveTotal.value(point.x)
                                   : negativeTotal.value(point.x));
                    drawLabel(point, x, pointValue, pointValue, total);
                }
            }
            painter.setFont(font);
        } else {
            painter.restore();
            if (error)
                *error = QStringLiteral("ggnative: unsupported geom '%1'").arg(geom);
            return false;
        }
    }
    painter.restore();
    return true;
}

} // namespace ggnative
