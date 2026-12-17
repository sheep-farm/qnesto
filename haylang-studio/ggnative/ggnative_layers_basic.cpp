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

bool paintBasicLayer(LayerPaintContext& c, QString* error) {
    Q_UNUSED(error);
    QPainter& painter = c.painter;
    const QRectF& plot = c.plot;
    const QVector<Point>& points = c.points;
    const QVector<QColor>& palette = c.palette;
    const QJsonObject& scale = c.scale;
    const QStringList& groups = c.groups;
    const QString& geom = c.geom;
    const QJsonObject& params = c.params;
    const QColor& fixedColor = c.fixedColor;
    const QColor& fixedFill = c.fixedFill;
    const QColor& fixed = c.fixed;
    const double alpha = c.alpha;
    const int layerGroupCount = c.layerGroupCount;
    const QVector<QVector<Point>>& groupedLayer = c.groupedLayer;
    const double colorMinimum = c.colorMinimum;
    const double colorMaximum = c.colorMaximum;
    const bool continuousColor = c.continuousColor;
    const bool flip = c.flip;
    const bool categoricalX = c.categoricalX;
    const bool categoricalY = c.categoricalY;
    const bool surfaceDark = c.surfaceDark;
    const double viewScale = c.viewScale;
    const bool selectionActive = c.selectionActive;
    const QSet<int>& selectionRows = c.selectionRows;
    const int xTransKind = c.xTransKind;
    const int yTransKind = c.yTransKind;
    const bool xReverse = c.xReverse;
    const bool yReverse = c.yReverse;
    const double xMin = c.xMin;
    const double xMax = c.xMax;
    const double yMin = c.yMin;
    const double yMax = c.yMax;
    const double dataXMin = c.dataXMin;
    const double dataXMax = c.dataXMax;
    const QString& xName = c.xName;
    const QString& yName = c.yName;
    const QFont& font = c.font;
    const QColor& ink = c.ink;
    const QVector<BinGrid>& binGrids = c.binGrids;
    const QVector<HexGrid>& hexGrids = c.hexGrids;
    const bool haveBinCount = c.haveBinCount;
    const double binCountMinimum = c.binCountMinimum;
    const double binCountMaximum = c.binCountMaximum;
    const QJsonObject binColorScale = c.binColorScale;
    auto groupOf = [&](int pointIndex) { return c.groupOf(pointIndex); };
    auto colorOf = [&](int pointIndex) { return c.colorOf(pointIndex); };
    auto labelOf = [&](int pointIndex) { return c.labelOf(pointIndex); };
    auto lineStyle = [&]() { return c.lineStyle(); };
    auto penStyle = [&](int pointIndex) { return c.penStyleFor(pointIndex); };
    auto styledPen = [&](const QColor& color, double width, int pointIndex) {
        return c.styledPen(color, width, pointIndex);
    };
    auto ax = [&](double x) { return c.ax(x); };
    auto ay = [&](double y) { return c.ay(y); };
    auto fx = [&](double x) { return c.fx(x); };
    auto fy = [&](double y) { return c.fy(y); };
    auto at = [&](double x, double y) { return c.at(x, y); };
    auto mx = [&](double x) { return c.mx(x); };
    auto my = [&](double y) { return c.my(y); };
    auto axisStepFor = [&](bool vertical) { return c.axisStepFor(vertical); };
    auto sizeRadius = [&](double value, double configured) {
        return c.sizeRadius(value, configured);
    };
    auto pointAlpha = [&](const Point& point, double layerAlpha) {
        return c.pointAlpha(point, layerAlpha);
    };
    auto lineWidthFor = [&](int pointIndex, double fallback) {
        return c.lineWidthFor(pointIndex, fallback);
    };
    auto appendSegment = [&](QPainterPath& path, double x0, double y0,
                             double x1, double y1) {
        if (!c.polar) {
            path.lineTo(at(x1, y1));
            return;
        }
        const int steps = 16;
        for (int step = 1; step <= steps; ++step) {
            const double t = double(step) / steps;
            path.lineTo(c.polarPoint(x0 + (x1 - x0) * t,
                                     y0 + (y1 - y0) * t));
        }
    };

    if (geom == QLatin1String("point") ||
        geom == QLatin1String("jitter") ||
        geom == QLatin1String("count") ||
        geom == QLatin1String("qq")) {

        const double configuredSize =
            params.value(QStringLiteral("size")).toDouble(4.0);
        const double radius = configuredSize / 2.0;
        const int layerShape = parsePointShape(params);
        const QString position =
            params.value(QStringLiteral("position")).toString().toLower();
        const bool jitter =
            geom == QLatin1String("jitter") ||
            position == QLatin1String("jitter");
        const bool jitterDodge =
            position == QLatin1String("jitterdodge") && layerGroupCount > 1;
        const bool dodgePoints =
            layerGroupCount > 1 &&
            (position == QLatin1String("dodge") || jitterDodge);
        std::map<double, std::set<int>> dodgeGroups;
        if (dodgePoints)
            for (const Point& point : points)
                dodgeGroups[point.x].insert(groupOf(point.index));
        double width = 0.0;
        double height = 0.0;
        if (jitter || jitterDodge) {
            width = params.contains(QStringLiteral("width"))
                ? params.value(QStringLiteral("width")).toDouble(0.4)
                : axisStepFor(false) * 0.4;
            height = params.contains(QStringLiteral("height"))
                ? params.value(QStringLiteral("height")).toDouble(0.4)
                : axisStepFor(true) * 0.4;
        }
        const double dodgeWidth = params.contains(QStringLiteral("dodge_width"))
            ? params.value(QStringLiteral("dodge_width")).toDouble(0.75)
            : (categoricalX ? 0.75 : axisStepFor(false) * 0.75);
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
            double pointAlphaValue =
                pointAlpha(point, std::clamp(alpha, 0.05, 1.0));
            if (selectionActive && !selectionRows.contains(point.sourceRow))
                pointAlphaValue *= 0.15;
            color.setAlphaF(std::clamp(pointAlphaValue, 0.02, 1.0));
            double x = point.x;
            double y = point.y;
            if (dodgePoints) {
                const std::set<int>& set = dodgeGroups[x];
                const int count = int(set.size());
                const int position = int(std::distance(
                    set.begin(), set.find(groupOf(point.index))));
                x += (position - (count - 1) / 2.0) * dodgeWidth;
            }
            if (jitter || jitterDodge) {
                x += jitterUnit(point.index, 1.0) * width / 2.0;
                y += jitterUnit(point.index, 78.233) * height / 2.0;
            }
            const double markerRadius =
                (point.hasSize ? sizeRadius(point.sizeValue, configuredSize)
                               : radius) *
                viewScale;
            drawPointMarker(
                painter, at(x, y),
                point.hasShapeCode ? point.shapeCode : layerShape,
                color, markerRadius);
        }

    }
    else if (geom == QLatin1String("line") || geom == QLatin1String("path") || geom == QLatin1String("step")) {

        const double width = params.value(QStringLiteral("linewidth")).toDouble(1.6);
        auto blend = [](const QColor& a, const QColor& b) {
            return QColor((a.red() + b.red()) / 2,
                          (a.green() + b.green()) / 2,
                          (a.blue() + b.blue()) / 2, (a.alpha() + b.alpha()) / 2);
        };
        const QJsonObject& theme = c.themeLabs;
        auto parseLineColor = [](const QJsonValue& value, QColor* out) {
            if (value.isString()) {
                const QColor color(value.toString());
                if (!color.isValid()) return false;
                *out = color;
                return true;
            }
            if (value.isObject()) {
                const QJsonObject object = value.toObject();
                for (const char* key : {"color", "colour", "fill"}) {
                    const QColor color(object.value(QString::fromLatin1(key)).toString());
                    if (color.isValid()) {
                        *out = color;
                        return true;
                    }
                }
            }
            return false;
        };
        bool haveThreshold = false;
        double rawThreshold = 0.0;
        for (const char* key : {"threshold", "yintercept"}) {
            const QString name = QString::fromLatin1(key);
            if (!params.contains(name)) continue;
            const QJsonValue value = params.value(name);
            bool ok = value.isDouble();
            const double parsed = value.isString() ? value.toString().toDouble(&ok)
                                                   : value.toDouble();
            if (ok && std::isfinite(parsed)) {
                rawThreshold = parsed;
                haveThreshold = true;
            }
            break;
        }
        if (!haveThreshold) {
            const QJsonValue value = theme.value(QStringLiteral("line.threshold"));
            bool ok = value.isDouble();
            const double parsed = value.isString() ? value.toString().toDouble(&ok)
                                                   : value.toDouble();
            if (ok && std::isfinite(parsed)) {
                rawThreshold = parsed;
                haveThreshold = true;
            }
        }
        double thresholdValue = 0.0;
        if (haveThreshold && transDomain(rawThreshold, yTransKind)) {
            thresholdValue = transform(rawThreshold, yTransKind);
        } else {
            haveThreshold = false;
        }
        QColor layerBelowColor;
        bool layerBelowSet = false;
        for (const char* key : {"color.below", "color_below", "below_color"}) {
            const QString name = QString::fromLatin1(key);
            if (!params.contains(name)) continue;
            layerBelowSet = true;
            parseLineColor(params.value(name), &layerBelowColor);
            break;
        }
        QColor themeBelowColor;
        const bool themeBelowSet = parseLineColor(
            theme.value(QStringLiteral("line.below")), &themeBelowColor);
        QColor themeAboveColor;
        const bool themeAboveSet = parseLineColor(
            theme.value(QStringLiteral("line.above")), &themeAboveColor);
        const bool splitActive = haveThreshold &&
            (layerBelowColor.isValid() || themeBelowSet || themeAboveSet ||
             layerBelowSet);
        for (int group = 0; group < groupedLayer.size(); ++group) {
            QVector<Point> line = groupedLayer[group];
            if (line.size() < 2) continue;
            if (geom != QLatin1String("path"))
                std::sort(line.begin(), line.end(),
                          [](const Point& a, const Point& b) { return a.x < b.x; });
            const QString direction =
                params.value(QStringLiteral("direction"))
                    .toString().toLower();
            auto drawSeg = [&](double x0, double y0, double x1, double y1,
                               int index, const QColor& color) {
                QPainterPath segment;
                segment.moveTo(at(x0, y0));
                appendSegment(segment, x0, y0, x1, y1);
                QPen pen = styledPen(color, lineWidthFor(index, width), index);
                pen.setCapStyle(Qt::RoundCap);
                painter.setPen(pen);
                painter.drawPath(segment);
            };
            if (splitActive) {
                const QColor groupBase = fixed.isValid()
                    ? fixed : palette[group % palette.size()];
                // color= / color.above is the base line color; theme defaults
                // apply only on the side not explicitly set on the layer.
                const QColor aboveColor = fixed.isValid()
                    ? fixed
                    : (themeAboveSet ? themeAboveColor : groupBase);
                const QColor belowColor = layerBelowColor.isValid()
                    ? layerBelowColor
                    : (themeBelowSet ? themeBelowColor : groupBase);
                auto sideColor = [&](bool below, const QColor& base) {
                    if (below) return belowColor.isValid() ? belowColor : base;
                    if (fixed.isValid() || themeAboveSet) return aboveColor;
                    return base;
                };
                auto drawPiece = [&](double x0, double y0, double x1, double y1,
                                     int index, const QColor& base) {
                    const bool below0 = y0 < thresholdValue;
                    const bool below1 = y1 < thresholdValue;
                    if (below0 == below1) {
                        drawSeg(x0, y0, x1, y1, index, sideColor(below0, base));
                        return;
                    }
                    const double dy = y1 - y0;
                    double t = dy != 0.0 ? (thresholdValue - y0) / dy : 0.0;
                    t = std::clamp(t, 0.0, 1.0);
                    const double xm = x0 + (x1 - x0) * t;
                    if (t > 1e-9)
                        drawSeg(x0, y0, xm, thresholdValue, index,
                                sideColor(below0, base));
                    if (t < 1.0 - 1e-9)
                        drawSeg(xm, thresholdValue, x1, y1, index,
                                sideColor(below1, base));
                };
                for (int i = 1; i < line.size(); ++i) {
                    const Point& a = line[i - 1];
                    const Point& b = line[i];
                    const int index = a.index;
                    const QColor base = continuousColor
                        ? blend(colorOf(a.index), colorOf(b.index)) : groupBase;
                    if (geom == QLatin1String("step")) {
                        if (direction == QLatin1String("vh")) {
                            drawPiece(a.x, a.y, a.x, b.y, index, base);
                            drawPiece(a.x, b.y, b.x, b.y, index, base);
                        } else if (direction == QLatin1String("mid")) {
                            const double middle = (a.x + b.x) / 2.0;
                            drawPiece(a.x, a.y, middle, a.y, index, base);
                            drawPiece(middle, a.y, middle, b.y, index, base);
                            drawPiece(middle, b.y, b.x, b.y, index, base);
                        } else {
                            drawPiece(a.x, a.y, b.x, a.y, index, base);
                            drawPiece(b.x, a.y, b.x, b.y, index, base);
                        }
                    } else {
                        drawPiece(a.x, a.y, b.x, b.y, index, base);
                    }
                }
                continue;
            }
            if (continuousColor) {
                for (int i = 1; i < line.size(); ++i) {
                    const QColor color = blend(
                        colorOf(line[i - 1].index), colorOf(line[i].index));
                    const int index = line[i - 1].index;
                    if (geom == QLatin1String("step")) {
                        if (direction == QLatin1String("vh")) {
                            drawSeg(line[i - 1].x, line[i - 1].y,
                                    line[i - 1].x, line[i].y, index, color);
                        } else if (direction == QLatin1String("mid")) {
                            const double middle =
                                (line[i - 1].x + line[i].x) / 2.0;
                            drawSeg(line[i - 1].x, line[i - 1].y, middle,
                                    line[i - 1].y, index, color);
                            drawSeg(middle, line[i - 1].y, middle, line[i].y,
                                    index, color);
                        } else {
                            drawSeg(line[i - 1].x, line[i - 1].y, line[i].x,
                                    line[i - 1].y, index, color);
                        }
                    }
                    drawSeg(line[i - 1].x, line[i - 1].y, line[i].x,
                            line[i].y, index, color);
                }
                continue;
            }
            QColor color = fixed.isValid() ? fixed
                : (palette[group % palette.size()]);
            QPen pen = styledPen(color, lineWidthFor(line[0].index, width),
                                 line[0].index);
            pen.setCapStyle(Qt::RoundCap);
            painter.setPen(pen);
            QPainterPath path;
            path.moveTo(at(line[0].x, line[0].y));
            for (int i = 1; i < line.size(); ++i) {
                if (geom == QLatin1String("step")) {
                    if (direction == QLatin1String("vh")) {
                        appendSegment(path, line[i - 1].x, line[i - 1].y,
                                      line[i - 1].x, line[i].y);
                    } else if (direction == QLatin1String("mid")) {
                        const double middle =
                            (line[i - 1].x + line[i].x) / 2.0;
                        appendSegment(path, line[i - 1].x, line[i - 1].y,
                                      middle, line[i - 1].y);
                        appendSegment(path, middle, line[i - 1].y,
                                      middle, line[i].y);
                    } else {
                        appendSegment(path, line[i - 1].x, line[i - 1].y,
                                      line[i].x, line[i - 1].y);
                    }
                }
                appendSegment(path, line[i - 1].x, line[i - 1].y,
                              line[i].x, line[i].y);
            }
            painter.drawPath(path);
        }

    }
    else if (geom == QLatin1String("area") || geom == QLatin1String("ribbon")) {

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
                    lineWidthFor(line.first().index,
                                 std::clamp(params.value(QStringLiteral("linewidth"))
                                                .toDouble(1.0),
                                            0.5, 4.0)),
                    penStyle(line.first().index)));
                painter.setBrush(Qt::NoBrush);
                painter.drawPolygon(polygon);
            }
        }

    }
    else if (geom == QLatin1String("smooth")) {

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
                                lineWidthFor(set.isEmpty() ? 0 : set.first().index,
                                             params.value(QStringLiteral("linewidth"))
                                                 .toDouble(2.0)),
                                penStyle(set.isEmpty() ? 0 : set.first().index),
                                Qt::RoundCap));
            painter.setBrush(Qt::NoBrush);
            if (loess) {
                QPainterPath path;
                path.moveTo(at(curveX.first(), curveY.first()));
                for (int i = 1; i < curveX.size(); ++i)
                    appendSegment(path, curveX[i - 1], curveY[i - 1],
                                  curveX[i], curveY[i]);
                painter.drawPath(path);
            } else if (c.polar) {
                QPainterPath path;
                path.moveTo(at(curveX.first(), curveY.first()));
                const int samples = 64;
                for (int i = 1; i <= samples; ++i) {
                    const double t = double(i) / samples;
                    const double x = curveX.first() +
                        (curveX.last() - curveX.first()) * t;
                    const double y = curveY.first() +
                        (curveY.last() - curveY.first()) * t;
                    path.lineTo(c.polarPoint(x, y));
                }
                painter.drawPath(path);
            } else {
                painter.drawLine(at(curveX.first(), curveY.first()),
                                 at(curveX.last(), curveY.last()));
            }
        }

    }
    else if (geom == QLatin1String("bar") || geom == QLatin1String("col")) {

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
        if (countBars) {
            const QString yStat =
                c.la.afterStat.value(QStringLiteral("y")).toString();
            double totalWeight = 0.0;
            for (const Point& point : countedPoints)
                totalWeight += point.y;
            if ((yStat == QLatin1String("prop") ||
                 yStat == QLatin1String("density")) &&
                totalWeight > 0.0) {
                const double divisor = width > 0.0
                    ? totalWeight * width : totalWeight;
                for (Point& point : countedPoints)
                    point.y = yStat == QLatin1String("prop")
                        ? point.y / totalWeight
                        : point.y / divisor;
            }
        }
        QString position = params.value(QStringLiteral("position")).toString();
        if (position.isEmpty())
            position = layerGroupCount > 1 ? QStringLiteral("stack")
                                           : QStringLiteral("identity");
        const bool dodge2 = position == QLatin1String("dodge2") &&
                            layerGroupCount > 1;
        const bool dodge = (position == QLatin1String("dodge") || dodge2) &&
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
            if (c.polar) {
                const QPointF origin = c.polarOrigin();
                const double a0 = c.polarAngle(center - slot / 2.0);
                const double a1 = c.polarAngle(center + slot / 2.0);
                const double r0 = c.polarRadius(bottom);
                const double r1 = c.polarRadius(top);
                constexpr double degrees = 180.0 / M_PI;
                const double start = 90.0 - a0 * degrees;
                const double sweep = -(a1 - a0) * degrees;
                const QRectF outer(origin.x() - r1, origin.y() - r1,
                                   r1 * 2.0, r1 * 2.0);
                QPainterPath band;
                if (r0 <= 0.01) {
                    band.moveTo(origin);
                    band.arcTo(outer, start, sweep);
                    band.closeSubpath();
                } else {
                    const QRectF inner(origin.x() - r0, origin.y() - r0,
                                       r0 * 2.0, r0 * 2.0);
                    band.arcMoveTo(outer, start);
                    band.arcTo(outer, start, sweep);
                    band.lineTo(origin.x() + r0 * std::sin(a1),
                                origin.y() - r0 * std::cos(a1));
                    band.arcTo(inner, start + sweep, -sweep);
                    band.closeSubpath();
                }
                painter.drawPath(band);
                return;
            }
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
                    const double dodgeTotal =
                        params.contains(QStringLiteral("dodge_width"))
                            ? params.value(QStringLiteral("dodge_width"))
                                  .toDouble(width)
                            : width;
                    slot = dodgeTotal / std::max(1, count);
                    center = point.x +
                             (positionIndex - (count - 1) / 2.0) * slot;
                    if (dodge2) {
                        const double padding = std::clamp(
                            params.value(QStringLiteral("padding"))
                                .toDouble(0.1),
                            0.0, 0.9);
                        slot *= 1.0 - padding;
                    }
                }
                drawBar(point.index, baseline, point.y, center, slot);
            }
        }

    }
    else if (geom == QLatin1String("errorbar")) {

        const double width = std::clamp(
            params.value(QStringLiteral("width")).toDouble(5.0), 1.0, 16.0);
        for (const Point& point : points) {
            if (!point.hasLo || !point.hasHi) continue;
            QColor color = fixed.isValid() ? fixed : colorOf(point.index);
            painter.setPen(QPen(color,
                lineWidthFor(point.index, std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.2),
                    0.5, 4.0)),
                penStyle(point.index)));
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

    }
    else if (geom == QLatin1String("dotplot")) {

        const double bins = std::clamp(
            params.value(QStringLiteral("bins")).toInt(30), 1, 200);
        const double configured = params.value(QStringLiteral("binwidth"))
                                      .toDouble(0.0);
        const double width = configured > 0.0
            ? configured : (xMax - xMin) / std::max(1.0, bins);
        const double dotSize = std::clamp(
            params.value(QStringLiteral("size")).toDouble(6.0), 1.0, 16.0);
        const double radius = dotSize / 2.0;
        const double stackRatio = std::clamp(
            params.value(QStringLiteral("stackratio")).toDouble(1.0),
            0.2, 2.0);
        const double spacing = radius * 2.0 * stackRatio;
        const QString stackDir =
            params.value(QStringLiteral("stackdir")).toString().toLower();
        QHash<int, int> totals;
        if (width > 0.0)
            for (const Point& point : points)
                ++totals[int(std::floor((point.x - xMin) / width))];
        QHash<int, int> levels;
        for (const Point& point : points) {
            if (!(width > 0.0)) continue;
            const int bin = int(std::floor((point.x - xMin) / width));
            const int level = levels[bin]++;
            const int total = std::max(1, totals.value(bin));
            double offset = (level + 0.5) * spacing;
            if (stackDir == QLatin1String("down"))
                offset = -(level + 0.5) * spacing;
            else if (stackDir == QLatin1String("center"))
                offset = (level - (total - 1) / 2.0) * spacing;
            const double centerX = xMin + (bin + 0.5) * width;
            const QPointF base = at(centerX, 0.0);
            const QPointF center = flip
                ? QPointF(base.x() - offset, base.y())
                : QPointF(base.x(), base.y() - offset);
            QColor color = fixed.isValid() ? fixed : colorOf(point.index);
            color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
            painter.setPen(QPen(color.darker(135), 0.7));
            painter.setBrush(color);
            painter.drawEllipse(center, radius, radius);
        }

    }
    else if (geom == QLatin1String("linerange") || geom == QLatin1String("pointrange")) {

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
            painter.setPen(QPen(color, lineWidthFor(point.index, width),
                                penStyle(point.index), Qt::RoundCap));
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

    }
    return true;
}

} // namespace ggnative
