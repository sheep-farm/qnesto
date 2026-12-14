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

bool paintAnnotationLayer(LayerPaintContext& c, QString* error) {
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
    auto styledPen = [&](const QColor& color, double width, int index) {
        return c.styledPen(color, width, index);
    };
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
    auto drawLineLabel = [&](const QString& text, const QPointF& position,
                             double degrees) {
        c.drawLineLabel(text, position, degrees);
    };
    auto connectorLabel = [&](const Point& point) {
        return c.connectorLabel(point);
    };
    auto readableAngle = [](double degrees) {
        return LayerPaintContext::readableAngle(degrees);
    };

    if (geom == QLatin1String("blank")) {
        return true;
    }
    else if (geom == QLatin1String("polygon") || geom == QLatin1String("sf") ||
        geom == QLatin1String("map")) {
        const double lineWidth = std::clamp(
            params.value(QStringLiteral("linewidth")).toDouble(0.6),
            0.0, 4.0);
        for (int group = 0; group < groupedLayer.size(); ++group) {
            const QVector<Point>& set = groupedLayer.at(group);
            if (set.size() < 3) continue;
            QPolygonF polygon;
            for (const Point& point : set)
                polygon << at(point.x, point.y);
            const Point& first = set.first();
            QColor fill = fixedFill.isValid()
                ? fixedFill
                : (continuousColor
                       ? gradientColor(first.colorValue, colorMinimum,
                                       colorMaximum, scale)
                       : palette[(group < 0 ? 0 : group) %
                                 std::max(1, int(palette.size()))]);
            fill.setAlphaF(std::clamp(alpha, 0.02, 1.0));
            const QColor outline = fixedColor.isValid()
                ? fixedColor : fill.darker(120);
            painter.setPen(QPen(outline, lineWidth));
            painter.setBrush(fill);
            painter.drawPolygon(polygon);
        }
    }
    else if (geom == QLatin1String("rect")) {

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

    }
    else if (geom == QLatin1String("spoke")) {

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
            painter.setPen(styledPen(
                color, lineWidthFor(point.index, width), point.index));
            const QPointF start = at(point.x, point.y);
            const QPointF end = at(point.xend, point.yend);
            painter.drawLine(start, end);
            if (arrow)
                drawArrowHead(painter, end, start, arrowSize, color);
        }

    }
    else if (geom == QLatin1String("segment")) {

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
            painter.setPen(styledPen(
                color, lineWidthFor(point.index, width), point.index));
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

    }
    else if (geom == QLatin1String("curve")) {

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
            painter.setPen(styledPen(color, width, point.index));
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

    }
    else if (geom == QLatin1String("tile") ||
             geom == QLatin1String("raster")) {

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

    }
    else if (geom == QLatin1String("rug")) {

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

    }
    else if (geom == QLatin1String("abline")) {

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
            if (!transDomain(dataY, yTransKind)) {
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
            if (transDomain(labelY, yTransKind) &&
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

    }
    else if (geom == QLatin1String("errorbarh")) {
        const double cap = std::clamp(
            params.value(QStringLiteral("height")).toDouble(5.0), 1.0, 16.0);
        for (const Point& point : points) {
            if (!point.hasXRange) continue;
            QColor color = fixed.isValid() ? fixed : colorOf(point.index);
            painter.setPen(styledPen(
                color,
                lineWidthFor(point.index, std::clamp(
                    params.value(QStringLiteral("linewidth")).toDouble(1.2),
                    0.5, 4.0)),
                point.index));
            const QPointF left = at(point.xlo, point.y);
            const QPointF right = at(point.xhi, point.y);
            painter.drawLine(left, right);
            if (flip) {
                painter.drawLine(QPointF(left.x() - cap, left.y()),
                                 QPointF(left.x() + cap, left.y()));
                painter.drawLine(QPointF(right.x() - cap, right.y()),
                                 QPointF(right.x() + cap, right.y()));
            } else {
                painter.drawLine(QPointF(left.x(), left.y() - cap),
                                 QPointF(left.x(), left.y() + cap));
                painter.drawLine(QPointF(right.x(), right.y() - cap),
                                 QPointF(right.x(), right.y() + cap));
            }
        }
    }
    else if (geom == QLatin1String("hline") || geom == QLatin1String("vline")) {

        const bool horizontal = geom == QLatin1String("hline");
        const double raw = horizontal
            ? params.value(QStringLiteral("yintercept")).toDouble()
            : params.value(QStringLiteral("xintercept")).toDouble();
        if ((horizontal ? yTransKind : xTransKind) == 1 && raw <= 0.0)
            return true;
        const double value = transform(raw, horizontal ? yTransKind : xTransKind);
        QColor color = fixed.isValid() ? fixed : palette[0];
        painter.setPen(styledPen(
            color,
            std::clamp(params.value(QStringLiteral("linewidth")).toDouble(1.2),
                       0.5, 4.0),
            -1));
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

    }
    else if (geom == QLatin1String("text_repel") ||
             geom == QLatin1String("label_repel")) {
        const bool labelBox = geom == QLatin1String("label_repel");

        struct RepelLabel {
            QPointF anchor;
            QPointF position;
            QSizeF size;
            QString text;
            QColor color;
            QFont font;
        };
        const double nudgeX =
            params.value(QStringLiteral("nudge_x")).toDouble(0.0);
        const double nudgeY =
            params.value(QStringLiteral("nudge_y")).toDouble(0.0);
        const double force = std::clamp(
            params.value(QStringLiteral("force")).toDouble(1.0),
            0.0, 10.0);
        const int iterations = std::clamp(
            params.value(QStringLiteral("max.iter")).toInt(80), 1, 500);
        const double boxPadding = std::max(
            0.0, params.value(QStringLiteral("box.padding"))
                     .toDouble(0.15));
        const double minSegment = std::max(
            0.0, params.value(QStringLiteral("min.segment.length"))
                     .toDouble(2.0));
        QColor segmentColor(params.value(QStringLiteral("segment.color"))
                                .toString());
        if (!segmentColor.isValid()) segmentColor = QColor("#666666");
        const double segmentWidth = std::max(
            0.2, params.value(QStringLiteral("segment.size"))
                     .toDouble(0.6));
        QVector<RepelLabel> labels;
        for (const Point& point : points) {
            QString text = labelOf(point.index);
            if (text.isEmpty())
                text = params.value(QStringLiteral("label")).toString();
            if (text.isEmpty()) continue;
            QFont textFont = font;
            const int size = params.value(QStringLiteral("size")).toInt(9);
            if (size > 0) textFont.setPointSize(size);
            if (params.value(QStringLiteral("face")).toString() ==
                QLatin1String("bold"))
                textFont.setBold(true);
            const QFontMetrics metrics(textFont);
            const QString elided =
                metrics.elidedText(text, Qt::ElideRight, 220);
            QColor color = fixed.isValid() ? fixed : colorOf(point.index);
            color.setAlphaF(std::clamp(alpha, 0.05, 1.0));
            RepelLabel label;
            label.anchor = at(point.x + nudgeX, point.y + nudgeY);
            label.position = label.anchor;
            label.size = QSizeF(metrics.horizontalAdvance(elided) + 8,
                                metrics.height() + 4);
            label.text = elided;
            label.color = color;
            label.font = textFont;
            labels << label;
        }
        const double padding = boxPadding * QFontMetrics(font).height();
        for (int iteration = 0; iteration < iterations; ++iteration) {
            bool moved = false;
            for (int i = 0; i < labels.size(); ++i) {
                for (int j = i + 1; j < labels.size(); ++j) {
                    RepelLabel& a = labels[i];
                    RepelLabel& b = labels[j];
                    const double dx = b.position.x() - a.position.x();
                    const double dy = b.position.y() - a.position.y();
                    const double overlapX =
                        (a.size.width() + b.size.width()) / 2.0 + padding -
                        std::abs(dx);
                    const double overlapY =
                        (a.size.height() + b.size.height()) / 2.0 + padding -
                        std::abs(dy);
                    if (overlapX <= 0.0 || overlapY <= 0.0) continue;
                    if (overlapX < overlapY) {
                        const double push = overlapX / 2.0 * force;
                        const double sign = dx >= 0.0 ? 1.0 : -1.0;
                        a.position.rx() -= sign * push;
                        b.position.rx() += sign * push;
                    } else {
                        const double push = overlapY / 2.0 * force;
                        const double sign = dy >= 0.0 ? 1.0 : -1.0;
                        a.position.ry() -= sign * push;
                        b.position.ry() += sign * push;
                    }
                    moved = true;
                }
            }
            for (RepelLabel& label : labels) {
                const double left = plot.left() + label.size.width() / 2.0;
                const double right = plot.right() - label.size.width() / 2.0;
                const double top = plot.top() + label.size.height() / 2.0;
                const double bottom = plot.bottom() - label.size.height() / 2.0;
                label.position.setX(std::clamp(label.position.x(), left, right));
                label.position.setY(std::clamp(label.position.y(), top, bottom));
            }
            if (!moved) break;
        }
        if (segmentColor.alpha() > 0) {
            painter.setPen(QPen(segmentColor, segmentWidth));
            for (const RepelLabel& label : labels) {
                if (QLineF(label.anchor, label.position).length() < minSegment)
                    continue;
                painter.drawLine(label.anchor, label.position);
            }
        }
        for (const RepelLabel& label : labels) {
            if (labelBox) {
                QColor boxFill(params.value(QStringLiteral("fill")).toString());
                if (!boxFill.isValid()) boxFill = QColor("#ffffff");
                QColor boxOutline(params.value(QStringLiteral("label.color"))
                                      .toString());
                if (!boxOutline.isValid()) boxOutline = QColor("#333333");
                const QRectF rect(
                    label.position.x() - label.size.width() / 2.0,
                    label.position.y() - label.size.height() / 2.0,
                    label.size.width(), label.size.height());
                painter.setPen(QPen(boxOutline, 1.0));
                painter.setBrush(boxFill);
                painter.drawRoundedRect(rect, 4, 4);
                painter.setPen(QColor("#222222"));
            } else {
                painter.setPen(label.color);
            }
            drawRichText(
                painter,
                QRectF(label.position.x() - label.size.width() / 2.0,
                       label.position.y() - label.size.height() / 2.0,
                       label.size.width(), label.size.height()),
                label.text, label.font, labelBox ? QColor("#222222")
                                                 : label.color,
                Qt::AlignCenter);
        }
        painter.setFont(font);

    }
    else if (geom == QLatin1String("text") || geom == QLatin1String("label")) {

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
        const double stackVjust = std::clamp(
            params.value(QStringLiteral("vjust")).toDouble(0.5), 0.0, 1.0);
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
                drawRichText(painter, box, label, textFont, color,
                             Qt::AlignCenter);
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
                    drawRichText(painter, box, label, textFont, color,
                                 Qt::AlignCenter);
                } else {
                    const QRectF textRect(
                        shiftX, baselineY - textMetrics.ascent(),
                        textMetrics.horizontalAdvance(label) + 4,
                        textMetrics.height());
                    drawRichText(painter, textRect, label, textFont, color,
                                 Qt::AlignLeft | Qt::AlignVCenter);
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
                    drawLabel(point, point.x,
                              low + (high - low) * stackVjust,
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

    }
    return true;
}

} // namespace ggnative
