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
#include <set>
#include <map>
#include <set>

namespace ggnative {

bool paintStatsLayer(LayerPaintContext& c, QString* error) {
    Q_UNUSED(error);
    QPainter& painter = c.painter;
    const QRectF& plot = c.plot;
    const QVector<Point>& points = c.points;
    const QVector<QColor>& palette = c.palette;
    const QJsonObject& scale = c.scale;
    const QStringList& groups = c.groups;
    const QString& geom = c.geom;
    const QJsonObject& params = c.params;
    const int layerIndex = c.layerIndex;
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
    auto groupStyle = [&](int group) {
        return penStyle(groupedLayer[group].isEmpty()
                            ? 0 : groupedLayer[group].first().index);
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

    if (geom == QLatin1String("freqpoly")) {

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
        const QString yStat =
            c.la.afterStat.value(QStringLiteral("y")).toString();
        double totalCount = 0.0;
        for (const QVector<double>& counts : countsByGroup)
            for (double count : counts) totalCount += count;
        auto statValue = [&](double count, double binWidth) {
            if (yStat == QLatin1String("prop") && totalCount > 0.0)
                return count / totalCount;
            if (yStat == QLatin1String("density") && totalCount > 0.0 &&
                binWidth > 0.0)
                return count / (totalCount * binWidth);
            return count;
        };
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
            painter.setPen(QPen(color,
                                lineWidthFor(groupedLayer[group].value(0).index,
                                             lineWidth),
                                groupStyle(group), Qt::RoundCap));
            QPainterPath path;
            for (int bin = 0; bin < counts.size(); ++bin) {
                const double stat = statValue(
                    counts[bin], edges[bin + 1] - edges[bin]);
                const double value = stack ? base[bin] + stat : stat;
                if (stack) base[bin] = value;
                const QPointF screen =
                    at((edges[bin] + edges[bin + 1]) / 2.0, value);
                if (bin == 0) path.moveTo(screen);
                else path.lineTo(screen);
            }
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }

    }
    else if (geom == QLatin1String("histogram")) {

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
        const QString yStat =
            c.la.afterStat.value(QStringLiteral("y")).toString();
        double totalCount = 0.0;
        for (const QVector<double>& counts : countsByGroup)
            for (double count : counts) totalCount += count;
        auto statValue = [&](double count, double binWidth) {
            if (yStat == QLatin1String("prop") && totalCount > 0.0)
                return count / totalCount;
            if (yStat == QLatin1String("density") && totalCount > 0.0 &&
                binWidth > 0.0)
                return count / (totalCount * binWidth);
            return count;
        };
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
        QString fillStat =
            c.la.afterStat.value(QStringLiteral("fill")).toString();
        if (fillStat.isEmpty())
            fillStat =
                c.la.afterStat.value(QStringLiteral("color")).toString();
        const bool mappedFill =
            fillStat == QLatin1String("count") ||
            fillStat == QLatin1String("prop") ||
            fillStat == QLatin1String("density");
        double fillStatMin = 0.0;
        double fillStatMax = 1.0;
        if (mappedFill) {
            bool firstStat = true;
            for (int bin = 0; bin < edges.size() - 1; ++bin) {
                const double width = edges[bin + 1] - edges[bin];
                double binTotal = 0.0;
                for (const QVector<double>& counts : countsByGroup)
                    binTotal += counts.value(bin, 0.0);
                for (const QVector<double>& counts : countsByGroup) {
                    double value = counts.value(bin, 0.0);
                    if (fill) {
                        value = binTotal > 0.0 ? value / binTotal : 0.0;
                    } else {
                        value = statValue(value, width);
                    }
                    if (firstStat) {
                        fillStatMin = fillStatMax = value;
                        firstStat = false;
                    } else {
                        fillStatMin = std::min(fillStatMin, value);
                        fillStatMax = std::max(fillStatMax, value);
                    }
                }
            }
        }
        QJsonObject fillGradient = scale;
        if (fillGradient.value(QStringLiteral("type")).toString() !=
            QLatin1String("gradient"))
            fillGradient = QJsonObject{{QStringLiteral("type"),
                                        QStringLiteral("gradient")}};
        auto statFillColor = [&](int group, double value) {
            if (!mappedFill) return fillColor(group);
            QColor color = gradientColor(value, fillStatMin, fillStatMax,
                                         fillGradient);
            color.setAlphaF(fillAlpha);
            return color;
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
                    const double share = total > 0.0 ? count / total : 0.0;
                    const QColor barFill = statFillColor(group, share);
                    drawHistogramBar(
                        edges[bin], edges[bin + 1], bottom, top, barFill,
                        mappedFill ? (fixedColor.isValid()
                                          ? fixedColor : barFill.darker(130))
                                   : outlineColor(group));
                    accumulator += count;
                }
            } else if (stack) {
                double accumulator = 0.0;
                for (int group = 0; group < countsByGroup.size(); ++group) {
                    const double count = countsByGroup[group].value(bin, 0.0);
                    const double value = statValue(
                        count, edges[bin + 1] - edges[bin]);
                    if (value <= 0.0) continue;
                    const QColor barFill = statFillColor(group, value);
                    drawHistogramBar(
                        edges[bin], edges[bin + 1], accumulator,
                        accumulator + value, barFill,
                        mappedFill ? (fixedColor.isValid()
                                          ? fixedColor : barFill.darker(130))
                                   : outlineColor(group));
                    accumulator += value;
                }
            } else if (dodge) {
                const int ng = std::max(1, int(countsByGroup.size()));
                const double slot =
                    (edges[bin + 1] - edges[bin]) / ng;
                for (int group = 0; group < countsByGroup.size(); ++group) {
                    const double count = countsByGroup[group].value(bin, 0.0);
                    const double value = statValue(
                        count, edges[bin + 1] - edges[bin]);
                    if (value <= 0.0) continue;
                    const double left = edges[bin] + slot * group;
                    const QColor barFill = statFillColor(group, value);
                    drawHistogramBar(
                        left, left + slot, 0.0, value, barFill,
                        mappedFill ? (fixedColor.isValid()
                                          ? fixedColor : barFill.darker(130))
                                   : outlineColor(group));
                }
            } else {
                for (int group = 0; group < countsByGroup.size(); ++group) {
                    const double count = countsByGroup[group].value(bin, 0.0);
                    const double value = statValue(
                        count, edges[bin + 1] - edges[bin]);
                    if (value <= 0.0) continue;
                    const QColor barFill = statFillColor(group, value);
                    drawHistogramBar(
                        edges[bin], edges[bin + 1], 0.0, value, barFill,
                        mappedFill ? (fixedColor.isValid()
                                          ? fixedColor : barFill.darker(130))
                                   : outlineColor(group));
                }
            }
        }

    }
    else if (geom == QLatin1String("density_2d_filled")) {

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
        if (!(dx > 0.0) || !(dy > 0.0)) return true;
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

    }
    else if (geom == QLatin1String("density_2d")) {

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
        if (!(dx > 0.0) || !(dy > 0.0)) return true;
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
            painter.setPen(QPen(color,
                                lineWidthFor(groupedLayer[group].value(0).index,
                                             width),
                                penStyle(groupedLayer[group].first().index),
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

    }
    else if (geom == QLatin1String("ecdf")) {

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
            painter.setPen(QPen(color,
                                lineWidthFor(groupedLayer[group].value(0).index,
                                             width),
                                penStyle(groupedLayer[group].first().index),
                                Qt::RoundCap));
            painter.setBrush(Qt::NoBrush);
            const QString yStat =
                c.la.afterStat.value(QStringLiteral("y")).toString();
            const double scaleY = yStat == QLatin1String("count")
                ? double(values.size()) : 1.0;
            QPainterPath path;
            path.moveTo(at(values.first(), 0.0));
            for (int i = 0; i < values.size(); ++i) {
                const double fraction =
                    double(i + 1) / double(values.size()) * scaleY;
                path.lineTo(at(values[i], fraction));
                if (i + 1 < values.size())
                    path.lineTo(at(values[i + 1], fraction));
            }
            painter.drawPath(path);
        }

    }
    else if (geom == QLatin1String("density")) {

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

    }
    else if (geom == QLatin1String("bin2d")) {

        if (layerIndex >= binGrids.size() || !haveBinCount) return true;
        const BinGrid& grid = binGrids[layerIndex];
        if (grid.nx <= 0 || grid.ny <= 0) return true;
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

    }
    else if (geom == QLatin1String("hex")) {

        if (layerIndex >= hexGrids.size() || !haveBinCount) return true;
        const HexGrid& grid = hexGrids[layerIndex];
        if (grid.counts.isEmpty()) return true;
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

    }
    else if (geom == QLatin1String("summary") ||
             geom == QLatin1String("summary_bin")) {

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
        if (geom == QLatin1String("summary_bin")) {
            const double bins = std::clamp(
                params.value(QStringLiteral("bins")).toInt(30), 1, 200);
            const double configuredWidth =
                params.value(QStringLiteral("binwidth")).toDouble(0.0);
            const double width = configuredWidth > 0.0
                ? configuredWidth : (xMax - xMin) / std::max(1.0, bins);
            if (width > 0.0) {
                for (const Point& point : points) {
                    const int bin =
                        int(std::floor((point.x - xMin) / width));
                    const double center = xMin + (bin + 0.5) * width;
                    samples[{center, groupOf(point.index)}] << point.y;
                }
            }
        } else {
            for (const Point& point : points)
                samples[{point.x, groupOf(point.index)}] << point.y;
        }
        std::map<double, std::set<int>> xGroups;
        for (const auto& entry : samples)
            xGroups[entry.first.first].insert(entry.first.second);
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
            painter.setPen(QPen(color,
                                lineWidthFor(groupedLayer[group].value(0).index,
                                             lineWidth),
                                groupStyle(group), Qt::RoundCap));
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

    }
    else if (geom == QLatin1String("boxplot") || geom == QLatin1String("violin")) {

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
        const bool dodge2 =
            params.value(QStringLiteral("position")).toString() ==
            QLatin1String("dodge2");
        const double dodgePadding = std::clamp(
            params.value(QStringLiteral("padding")).toDouble(0.1),
            0.0, 0.9);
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
                const double dodgeTotal =
                    params.contains(QStringLiteral("dodge_width"))
                        ? params.value(QStringLiteral("dodge_width"))
                              .toDouble(baseWidth)
                        : baseWidth;
                slot = dodgeTotal / std::max(1, count);
                center = x + (position - (count - 1) / 2.0) * slot;
                if (dodge2)
                    slot *= 1.0 - dodgePadding;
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

    }
    else if (geom == QLatin1String("function")) {

        const QString fun = params.value(QStringLiteral("fun"))
            .toString(QStringLiteral("identity"));
        const double a = params.value(QStringLiteral("a")).toDouble(1.0);
        const double b = params.value(QStringLiteral("b")).toDouble(1.0);
        const double c = params.value(QStringLiteral("c")).toDouble(0.0);
        const int samples = std::clamp(
            params.value(QStringLiteral("n")).toInt(101), 2, 1000);
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.6),
            0.5, 6.0);
        QColor color = fixed.isValid() ? fixed : palette[0];
        color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
        painter.setPen(QPen(color, lineWidth, lineStyle(),
                            Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        QPainterPath path;
        bool active = false;
        for (int i = 0; i <= samples; ++i) {
            const double xValue = xMin + (xMax - xMin) * i / samples;
            const double rawX = untransform(xValue, xTransKind);
            double rawY = 0.0;
            if (!evaluateFunction(fun, rawX, a, b, c, &rawY) ||
                !transDomain(rawY, yTransKind)) {
                active = false;
                continue;
            }
            const QPointF screen = at(xValue,
                                      transform(rawY, yTransKind));
            if (!active) {
                path.moveTo(screen);
                active = true;
            } else {
                path.lineTo(screen);
            }
        }
        painter.drawPath(path);

    }
    else if (geom == QLatin1String("summary_2d") ||
             geom == QLatin1String("summary_hex")) {

        const bool hex = geom == QLatin1String("summary_hex");
        bool haveZ = false;
        for (const Point& point : points)
            if (point.hasZ) { haveZ = true; break; }
        if (!haveZ) {
            if (error)
                *error = QStringLiteral(
                    "ggnative: summary_2d/summary_hex need aes(z = ...)");
            return false;
        }
        const QString fun = params.value(QStringLiteral("fun"))
            .toString(QStringLiteral("mean"));
        std::map<qint64, QVector<double>> buckets;
        double radius = 0.0, dx = 0.0, dy = 0.0;
        int nx = 0, ny = 0;
        double wx = 0.0, wy = 0.0;
        if (hex) {
            const int bins = std::clamp(
                params.value(QStringLiteral("bins")).toInt(30), 2, 200);
            const double spanX = xMax - xMin;
            radius = spanX > 0.0
                ? spanX / (1.5 * (bins - 1))
                : std::max(1e-9, (yMax - yMin) / (1.5 * (bins - 1)));
            if (!(radius > 0.0)) radius = 1e-9;
            dx = 1.5 * radius;
            dy = std::sqrt(3.0) * radius;
            for (const Point& point : points) {
                if (!point.hasZ) continue;
                const int cx = int(std::round((point.x - xMin) / dx));
                const double offset =
                    (std::abs(cx) % 2) != 0 ? 0.5 : 0.0;
                const int cy = int(std::round(
                    (point.y - yMin) / dy - offset));
                const qint64 key =
                    qint64(cy + 50000) * 100000 + (cx + 50000);
                buckets[key] << point.zValue;
            }
        } else {
            int bins = std::clamp(
                params.value(QStringLiteral("bins")).toInt(30), 1, 200);
            const QJsonArray widths =
                params.value(QStringLiteral("binwidth")).toArray();
            if (widths.size() >= 2) {
                wx = std::max(1e-12, widths.at(0).toDouble());
                wy = std::max(1e-12, widths.at(1).toDouble());
                nx = int(std::ceil((xMax - xMin) / wx));
                ny = int(std::ceil((yMax - yMin) / wy));
            } else {
                nx = bins;
                ny = bins;
                wx = (xMax - xMin) / nx;
                wy = (yMax - yMin) / ny;
            }
            nx = std::clamp(nx, 1, 500);
            ny = std::clamp(ny, 1, 500);
            for (const Point& point : points) {
                if (!point.hasZ) continue;
                const int ix = std::clamp(
                    int((point.x - xMin) / wx), 0, nx - 1);
                const int iy = std::clamp(
                    int((point.y - yMin) / wy), 0, ny - 1);
                buckets[qint64(iy + 50000) * 100000 + (ix + 50000)]
                    << point.zValue;
            }
        }
        double valueMin = 0.0, valueMax = 0.0;
        bool haveValue = false;
        QHash<qint64, double> values;
        for (auto& entry : buckets) {
            std::sort(entry.second.begin(), entry.second.end());
            double value = 0.0;
            if (!summaryValue(entry.second, fun.isEmpty()
                                                ? QStringLiteral("mean")
                                                : fun,
                              &value))
                continue;
            values[entry.first] = value;
            if (!haveValue) { valueMin = valueMax = value; haveValue = true; }
            else {
                valueMin = std::min(valueMin, value);
                valueMax = std::max(valueMax, value);
            }
        }
        if (!haveValue) return true;
        QJsonObject colorScale = binColorScale;
        if (colorScale.isEmpty()) {
            colorScale = QJsonObject{
                {QStringLiteral("low"), QStringLiteral("#440154")},
                {QStringLiteral("high"), QStringLiteral("#fde725")}};
        }
        const double fillAlpha = std::clamp(
            params.contains(QStringLiteral("alpha"))
                ? alpha : 0.85, 0.05, 1.0);
        for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
            const qint64 key = it.key();
            const int cx = int(key % 100000) - 50000;
            const int cy = int(key / 100000) - 50000;
            QColor color = gradientColor(it.value(), valueMin, valueMax,
                                         colorScale);
            color.setAlphaF(fillAlpha);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            if (hex) {
                const double offset =
                    (std::abs(cx) % 2) != 0 ? 0.5 : 0.0;
                const double centerX = xMin + cx * dx;
                const double centerY = yMin + (cy + offset) * dy;
                QPolygonF polygon;
                for (int i = 0; i < 6; ++i) {
                    const double angle = M_PI / 3.0 * i;
                    polygon << at(centerX + radius * std::cos(angle),
                                  centerY + radius * std::sin(angle));
                }
                painter.drawPolygon(polygon);
            } else {
                const double x0 = xMin + cx * wx;
                const double y0 = yMin + cy * wy;
                painter.drawRect(QRectF(at(x0, y0),
                                        at(x0 + wx, y0 + wy)).normalized());
            }
        }

    }
    else if (geom == QLatin1String("contour")) {

        double zMin = 0.0, zMax = 0.0;
        bool haveZ = false;
        for (const Point& point : points) {
            if (!point.hasZ) continue;
            if (!haveZ) { zMin = zMax = point.zValue; haveZ = true; }
            else {
                zMin = std::min(zMin, point.zValue);
                zMax = std::max(zMax, point.zValue);
            }
        }
        if (!haveZ) {
            if (error)
                *error = QStringLiteral(
                    "ggnative: geom_contour needs aes(z = ...)");
            return false;
        }
        int grid = std::clamp(
            params.value(QStringLiteral("bins")).toInt(40), 8, 120);
        std::set<double> uniqueX, uniqueY;
        for (const Point& point : points) {
            if (!point.hasZ) continue;
            uniqueX.insert(point.x);
            uniqueY.insert(point.y);
        }
        if (uniqueX.size() > 1)
            grid = std::min(grid, std::max(4, int(uniqueX.size()) - 1));
        if (uniqueY.size() > 1)
            grid = std::min(grid, std::max(4, int(uniqueY.size()) - 1));
        grid = std::clamp(grid, 4, 120);
        const double dx = (xMax - xMin) / grid;
        const double dy = (yMax - yMin) / grid;
        if (!(dx > 0.0) || !(dy > 0.0)) return true;
        QVector<double> sums((grid + 1) * (grid + 1), 0.0);
        QVector<int> counts((grid + 1) * (grid + 1), 0);
        for (const Point& point : points) {
            if (!point.hasZ) continue;
            const int ix = std::clamp(
                int(std::floor((point.x - xMin) / dx)), 0, grid);
            const int iy = std::clamp(
                int(std::floor((point.y - yMin) / dy)), 0, grid);
            const int index = iy * (grid + 1) + ix;
            sums[index] += point.zValue;
            ++counts[index];
        }
        QVector<char> filled(counts.size(), 0);
        for (int i = 0; i < counts.size(); ++i)
            if (counts[i] > 0) {
                sums[i] /= counts[i];
                filled[i] = 1;
            }
        for (int pass = 0; pass < 12; ++pass) {
            bool changed = false;
            for (int iy = 0; iy <= grid; ++iy) {
                for (int ix = 0; ix <= grid; ++ix) {
                    const int index = iy * (grid + 1) + ix;
                    if (filled[index]) continue;
                    double total = 0.0;
                    int neighbours = 0;
                    for (int oy = -1; oy <= 1; ++oy) {
                        for (int ox = -1; ox <= 1; ++ox) {
                            if (ox == 0 && oy == 0) continue;
                            const int nx = ix + ox;
                            const int ny = iy + oy;
                            if (nx < 0 || ny < 0 || nx > grid || ny > grid)
                                continue;
                            const int neighbour = ny * (grid + 1) + nx;
                            if (!filled[neighbour]) continue;
                            total += sums[neighbour];
                            ++neighbours;
                        }
                    }
                    if (neighbours > 0) {
                        sums[index] = total / neighbours;
                        filled[index] = 1;
                        changed = true;
                    }
                }
            }
            if (!changed) break;
        }
        auto zAt = [&](int ix, int iy, double* value) {
            const int index = iy * (grid + 1) + ix;
            if (!filled[index]) return false;
            *value = sums[index];
            return true;
        };
        QVector<double> levels;
        const QJsonArray configured =
            params.value(QStringLiteral("breaks")).toArray();
        if (configured.size() >= 2) {
            for (const QJsonValue& value : configured) {
                const double level = value.toDouble();
                if (level > zMin && level < zMax) levels << level;
            }
        }
        if (levels.isEmpty()) {
            const int count = std::clamp(
                params.value(QStringLiteral("levels")).toInt(8), 1, 40);
            for (int i = 1; i <= count; ++i)
                levels << zMin + (zMax - zMin) * double(i) /
                              double(count + 1);
        }
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.1),
            0.5, 6.0);
        const double contourAlpha = std::clamp(alpha, 0.05, 1.0);
        for (int iy = 0; iy < grid; ++iy) {
            for (int ix = 0; ix < grid; ++ix) {
                double z00 = 0.0, z10 = 0.0, z11 = 0.0, z01 = 0.0;
                if (!zAt(ix, iy, &z00) || !zAt(ix + 1, iy, &z10) ||
                    !zAt(ix, iy + 1, &z01) || !zAt(ix + 1, iy + 1, &z11))
                    continue;
                const double x0 = xMin + ix * dx;
                const double y0 = yMin + iy * dy;
                const double x1 = x0 + dx;
                const double y1 = y0 + dy;
                for (double level : levels) {
                    const int code = (z00 > level ? 1 : 0) |
                                     (z10 > level ? 2 : 0) |
                                     (z11 > level ? 4 : 0) |
                                     (z01 > level ? 8 : 0);
                    if (code == 0 || code == 15) continue;
                    auto cross = [](double a, double b, double za, double zb,
                                    double xa, double ya, double xb, double yb) {
                        const double denominator = zb - za;
                        const double t = std::abs(denominator) < 1e-12
                            ? 0.5 : (a - za) / denominator;
                        return QPointF(xa + (xb - xa) * t,
                                       ya + (yb - ya) * t);
                    };
                    const QPointF bottom = cross(level, 0, z00, z10,
                                                 x0, y0, x1, y0);
                    const QPointF right = cross(level, 0, z10, z11,
                                                x1, y0, x1, y1);
                    const QPointF top = cross(level, 0, z01, z11,
                                              x0, y1, x1, y1);
                    const QPointF left = cross(level, 0, z00, z01,
                                               x0, y0, x0, y1);
                    QColor color = fixedColor.isValid()
                        ? fixedColor
                        : (continuousColor
                               ? gradientColor(level, zMin, zMax, scale)
                               : palette[0]);
                    color.setAlphaF(contourAlpha);
                    painter.setPen(QPen(color,
                                        lineWidthFor(points.first().index,
                                                     lineWidth),
                                        penStyle(points.first().index),
                                        Qt::RoundCap));
                    auto line = [&](const QPointF& a, const QPointF& b) {
                        painter.drawLine(at(a.x(), a.y()), at(b.x(), b.y()));
                    };
                    switch (code) {
                    case 1: case 14: line(left, bottom); break;
                    case 2: case 13: line(bottom, right); break;
                    case 3: case 12: line(left, right); break;
                    case 4: case 11: line(right, top); break;
                    case 6: case 9: line(bottom, top); break;
                    case 7: case 8: line(left, top); break;
                    case 5: line(left, top); line(bottom, right); break;
                    case 10: line(left, bottom); line(right, top); break;
                    default: break;
                    }
                }
            }
        }

    }
    else if (geom == QLatin1String("contour_filled")) {
        double zMin = 0.0, zMax = 0.0;
        bool haveZ = false;
        for (const Point& point : points) {
            if (!point.hasZ) continue;
            if (!haveZ) { zMin = zMax = point.zValue; haveZ = true; }
            else {
                zMin = std::min(zMin, point.zValue);
                zMax = std::max(zMax, point.zValue);
            }
        }
        if (!haveZ) {
            if (error)
                *error = QStringLiteral(
                    "ggnative: geom_contour_filled needs aes(z = ...)");
            return false;
        }
        int grid = std::clamp(
            params.value(QStringLiteral("bins")).toInt(40), 8, 120);
        std::set<double> uniqueX, uniqueY;
        for (const Point& point : points) {
            if (!point.hasZ) continue;
            uniqueX.insert(point.x);
            uniqueY.insert(point.y);
        }
        if (uniqueX.size() > 1)
            grid = std::min(grid, std::max(4, int(uniqueX.size()) - 1));
        if (uniqueY.size() > 1)
            grid = std::min(grid, std::max(4, int(uniqueY.size()) - 1));
        grid = std::clamp(grid, 4, 120);
        const double dx = (xMax - xMin) / grid;
        const double dy = (yMax - yMin) / grid;
        if (!(dx > 0.0) || !(dy > 0.0)) return true;
        QVector<double> sums((grid + 1) * (grid + 1), 0.0);
        QVector<int> counts((grid + 1) * (grid + 1), 0);
        for (const Point& point : points) {
            if (!point.hasZ) continue;
            const int ix = std::clamp(
                int(std::floor((point.x - xMin) / dx)), 0, grid);
            const int iy = std::clamp(
                int(std::floor((point.y - yMin) / dy)), 0, grid);
            const int index = iy * (grid + 1) + ix;
            sums[index] += point.zValue;
            ++counts[index];
        }
        QVector<char> filled(counts.size(), 0);
        for (int i = 0; i < counts.size(); ++i)
            if (counts[i] > 0) {
                sums[i] /= counts[i];
                filled[i] = 1;
            }
        for (int pass = 0; pass < 12; ++pass) {
            bool changed = false;
            for (int iy = 0; iy <= grid; ++iy) {
                for (int ix = 0; ix <= grid; ++ix) {
                    const int index = iy * (grid + 1) + ix;
                    if (filled[index]) continue;
                    double total = 0.0;
                    int neighbours = 0;
                    for (int oy = -1; oy <= 1; ++oy) {
                        for (int ox = -1; ox <= 1; ++ox) {
                            if (ox == 0 && oy == 0) continue;
                            const int nx = ix + ox;
                            const int ny = iy + oy;
                            if (nx < 0 || ny < 0 || nx > grid || ny > grid)
                                continue;
                            const int neighbour = ny * (grid + 1) + nx;
                            if (!filled[neighbour]) continue;
                            total += sums[neighbour];
                            ++neighbours;
                        }
                    }
                    if (neighbours > 0) {
                        sums[index] = total / neighbours;
                        filled[index] = 1;
                        changed = true;
                    }
                }
            }
            if (!changed) break;
        }
        const int bands = std::clamp(
            params.value(QStringLiteral("levels")).toInt(8), 2, 40);
        QJsonObject bandScale = scale;
        if (bandScale.value(QStringLiteral("type")).toString() !=
            QLatin1String("gradient"))
            bandScale = QJsonObject{{QStringLiteral("type"),
                                     QStringLiteral("gradient")}};
        const double fillAlpha = std::clamp(
            params.value(QStringLiteral("alpha")).toDouble(0.85),
            0.05, 1.0);
        painter.setPen(Qt::NoPen);
        for (int iy = 0; iy < grid; ++iy) {
            for (int ix = 0; ix < grid; ++ix) {
                const int i00 = iy * (grid + 1) + ix;
                const int i10 = iy * (grid + 1) + ix + 1;
                const int i01 = (iy + 1) * (grid + 1) + ix;
                const int i11 = (iy + 1) * (grid + 1) + ix + 1;
                if (!filled[i00] || !filled[i10] || !filled[i01] ||
                    !filled[i11])
                    continue;
                const double z =
                    (sums[i00] + sums[i10] + sums[i01] + sums[i11]) / 4.0;
                const double span = zMax - zMin;
                int band = span > 0.0
                    ? int(std::floor((z - zMin) / span * bands))
                    : 0;
                band = std::clamp(band, 0, bands - 1);
                const double center =
                    zMin + span * (band + 0.5) / bands;
                QColor color = fixedFill.isValid()
                    ? fixedFill
                    : gradientColor(center, zMin, zMax, bandScale);
                color.setAlphaF(fillAlpha);
                painter.setBrush(color);
                const double x0 = xMin + ix * dx;
                const double y0 = yMin + iy * dy;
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
    else if (geom == QLatin1String("quantile")) {

        QVector<double> quantiles;
        const QJsonValue quantileValue =
            params.value(QStringLiteral("quantiles"));
        if (quantileValue.isArray()) {
            for (const QJsonValue& value : quantileValue.toArray())
                if (value.isDouble())
                    quantiles << std::clamp(value.toDouble(), 0.0, 1.0);
        } else if (quantileValue.isDouble()) {
            quantiles << std::clamp(quantileValue.toDouble(), 0.0, 1.0);
        }
        if (quantiles.isEmpty()) quantiles = {0.25, 0.5, 0.75};
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.4),
            0.5, 6.0);
        for (int group = 0; group < groupedLayer.size(); ++group) {
            const QVector<Point>& set = groupedLayer[group];
            if (set.size() < 3) continue;
            const QColor color = fixed.isValid() ? fixed : colorOf(
                set.first().index);
            const Qt::PenStyle style = groupStyle(group);
            for (double tau : quantiles) {
                double meanX = 0.0, meanY = 0.0;
                for (const Point& point : set) {
                    meanX += point.x;
                    meanY += point.y;
                }
                meanX /= set.size();
                meanY /= set.size();
                double sxx = 0.0, sxy = 0.0, syy = 0.0;
                for (const Point& point : set) {
                    const double dx = point.x - meanX;
                    const double dy = point.y - meanY;
                    sxx += dx * dx;
                    sxy += dx * dy;
                    syy += dy * dy;
                }
                double slope = sxx > 0.0 ? sxy / sxx : 0.0;
                double intercept = meanY - slope * meanX;
                for (int iteration = 0; iteration < 32; ++iteration) {
                    double sw = 0.0, swx = 0.0, swy = 0.0;
                    double swxx = 0.0, swxy = 0.0;
                    for (const Point& point : set) {
                        const double residual =
                            point.y - (intercept + slope * point.x);
                        const double base = residual >= 0.0
                            ? tau : (1.0 - tau);
                        const double weight =
                            base / std::max(std::abs(residual), 1e-6);
                        sw += weight;
                        swx += weight * point.x;
                        swy += weight * point.y;
                        swxx += weight * point.x * point.x;
                        swxy += weight * point.x * point.y;
                    }
                    const double denominator =
                        sw * swxx - swx * swx;
                    if (std::abs(denominator) < 1e-12) break;
                    slope = (sw * swxy - swx * swy) / denominator;
                    intercept = (swy - slope * swx) / sw;
                }
                double lowX = set.first().x, highX = set.first().x;
                for (const Point& point : set) {
                    lowX = std::min(lowX, point.x);
                    highX = std::max(highX, point.x);
                }
                painter.setPen(QPen(color,
                                    lineWidthFor(set.first().index, lineWidth),
                                    style, Qt::RoundCap));
                if (c.polar) {
                    QPainterPath path;
                    path.moveTo(at(lowX, intercept + slope * lowX));
                    const int samples = 48;
                    for (int i = 1; i <= samples; ++i) {
                        const double x = lowX +
                            (highX - lowX) * double(i) / samples;
                        path.lineTo(c.polarPoint(
                            x, intercept + slope * x));
                    }
                    painter.drawPath(path);
                } else {
                    painter.drawLine(at(lowX, intercept + slope * lowX),
                                     at(highX, intercept + slope * highX));
                }
            }
        }

    }
    else if (geom == QLatin1String("ellipse")) {

        const double level = std::clamp(
            params.value(QStringLiteral("level")).toDouble(0.95),
            0.01, 0.999);
        const double confidence =
            std::sqrt(std::max(0.0, -2.0 * std::log(1.0 - level)));
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(1.4),
            0.5, 6.0);
        const int steps = std::clamp(
            params.value(QStringLiteral("segments")).toInt(72), 16, 180);
        const bool filled = params.contains(QStringLiteral("fill")) ||
                            params.contains(QStringLiteral("alpha"));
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
            double sxx = 0.0, syy = 0.0, sxy = 0.0;
            for (const Point& point : set) {
                const double dx = point.x - meanX;
                const double dy = point.y - meanY;
                sxx += dx * dx;
                syy += dy * dy;
                sxy += dx * dy;
            }
            const double denom = std::max(1.0, double(set.size() - 1));
            sxx /= denom;
            syy /= denom;
            sxy /= denom;
            const double trace = sxx + syy;
            const double det = sxx * syy - sxy * sxy;
            const double root = std::sqrt(std::max(
                0.0, trace * trace / 4.0 - det));
            const double l1 = trace / 2.0 + root;
            const double l2 = std::max(0.0, trace / 2.0 - root);
            double v1x = 1.0, v1y = 0.0;
            if (std::abs(sxy) > 1e-12) {
                v1x = sxy;
                v1y = l1 - sxx;
            } else if (sxx < syy) {
                v1x = 0.0;
                v1y = 1.0;
            }
            const double norm = std::hypot(v1x, v1y);
            if (norm > 0.0) { v1x /= norm; v1y /= norm; }
            const double v2x = -v1y;
            const double v2y = v1x;
            const double a = std::sqrt(std::max(0.0, l1)) * confidence;
            const double b = std::sqrt(std::max(0.0, l2)) * confidence;
            QColor color = fixed.isValid() ? fixed : colorOf(set.first().index);
            QPolygonF polygon;
            for (int i = 0; i < steps; ++i) {
                const double t =
                    2.0 * M_PI * double(i) / double(steps);
                const double c = std::cos(t);
                const double s = std::sin(t);
                polygon << at(meanX + a * c * v1x + b * s * v2x,
                              meanY + a * c * v1y + b * s * v2y);
            }
            painter.setPen(QPen(color,
                                lineWidthFor(set.first().index, lineWidth),
                                groupStyle(group), Qt::RoundCap));
            if (filled) {
                QColor fill = fixedFill.isValid() ? fixedFill : color;
                fill.setAlphaF(std::clamp(alpha, 0.05, 1.0) * 0.35);
                painter.setBrush(fill);
            } else {
                painter.setBrush(Qt::NoBrush);
            }
            painter.drawPolygon(polygon);
        }

    }
    return true;
}

} // namespace ggnative
