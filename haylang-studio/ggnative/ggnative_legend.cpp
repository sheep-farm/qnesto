// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_legend.h"

#include "ggnative_extensions.h"
#include "ggnative_util.h"

#include <QFontMetrics>
#include <QJsonArray>

#include <algorithm>

namespace ggnative {

void paintLegend(LegendState& state) {
    QPainter& painter = *state.painter;
    const QRectF& plot = state.plot;
    const QFont& font = state.font;
    const QColor& ink = state.ink;
    const QColor background = state.background;
    const QColor titleInk = state.titleColor.isValid()
        ? state.titleColor : ink;
    const int legendMargin = std::max(0, state.margin);
    const double keyScale = state.keyScale > 0.0 ? state.keyScale : 1.0;
    const bool reverse = state.reverse;
    const QString keyGlyph = state.keyGlyph.toLower();
    const QJsonObject overrideAes = state.overrideAes;
    QColor keyOverride;
    for (const char* key : {"color", "colour", "fill"}) {
        const QColor candidate(
            overrideAes.value(QString::fromLatin1(key)).toString());
        if (candidate.isValid()) { keyOverride = candidate; break; }
    }
    const double keySizeOverride =
        overrideAes.value(QStringLiteral("size")).toDouble(0.0);
    auto drawLegendKey = [&](const QPointF& center, double radius,
                             const QColor& color) {
        painter.setBrush(keyOverride.isValid() ? keyOverride : color);
        painter.setPen(Qt::NoPen);
        if (keyGlyph == QLatin1String("rect") ||
            keyGlyph == QLatin1String("tile") ||
            keyGlyph == QLatin1String("square")) {
            painter.drawRect(QRectF(center.x() - radius, center.y() - radius,
                                    radius * 2.0, radius * 2.0));
        } else if (keyGlyph == QLatin1String("diamond")) {
            drawPointMarker(painter, center, 18,
                            keyOverride.isValid() ? keyOverride : color,
                            radius);
        } else if (keyGlyph == QLatin1String("triangle")) {
            drawPointMarker(painter, center, 17,
                            keyOverride.isValid() ? keyOverride : color,
                            radius);
        } else if (keyGlyph == QLatin1String("line")) {
            painter.setPen(QPen(keyOverride.isValid() ? keyOverride : color,
                                std::max(1.0, radius / 2.0)));
            painter.drawLine(QPointF(center.x() - radius, center.y()),
                             QPointF(center.x() + radius, center.y()));
        } else {
            painter.drawEllipse(center, radius, radius);
        }
    };
    const QFontMetrics metrics(font);
    const bool horizontalLegend = state.horizontalLegend;
    const bool legendLeft = state.legendLeft;
    const bool legendBottom = state.legendBottom;
    const bool legendTop = state.legendTop;
    const bool hasColorLegend = state.hasColorLegend;
    const bool hasSizeLegend = state.hasSizeLegend;
    const bool hasAlphaLegend = state.hasAlphaLegend;
    const bool hasShapeLegend = state.hasShapeLegend;
    const bool hasLineTypeLegend = state.hasLineTypeLegend;
    const bool hasLineWidthLegend = state.hasLineWidthLegend;
    const bool hasCountLegend = state.hasCountLegend;
    const bool continuousColor = state.continuousColor;
    const int right = state.right;
    const int secondarySpace = state.secondarySpace;
    const int legendPanel = state.legendPanel;
    const int legendGap = state.legendGap;
    const int legendColumns = state.legendColumns;
    const int legendRows = state.legendRows;
    const int legendEntryWidth = state.legendEntryWidth;
    const int legendTitleSize = state.legendTitleSize;
    const int legendHeight = state.legendHeight;
    const int legendTitleHeight = state.legendTitleHeight;
    const int colorBlockHeight = state.colorBlockHeight;
    const int sizeTitleHeight = state.sizeTitleHeight;
    const int sizeBlockHeight = state.sizeBlockHeight;
    const int alphaTitleHeight = state.alphaTitleHeight;
    const int alphaBlockHeight = state.alphaBlockHeight;
    const int shapeTitleHeight = state.shapeTitleHeight;
    const int shapeBlockHeight = state.shapeBlockHeight;
    const int shapeColumns = state.shapeColumns;
    const int shapeRows = state.shapeRows;
    const int shapeEntryWidth = state.shapeEntryWidth;
    const int lineTypeTitleHeight = state.lineTypeTitleHeight;
    const int lineTypeBlockHeight = state.lineTypeBlockHeight;
    const int lineTypeColumns = state.lineTypeColumns;
    const int lineTypeRows = state.lineTypeRows;
    const int lineTypeEntryWidth = state.lineTypeEntryWidth;
    const int lineWidthTitleHeight = state.lineWidthTitleHeight;
    const int lineWidthBlockHeight = state.lineWidthBlockHeight;
    const int countTitleHeight = state.countTitleHeight;
    const int countBlockHeight = state.countBlockHeight;
    const double colorMinimum = state.colorMinimum;
    const double colorMaximum = state.colorMaximum;
    const double binCountMinimum = state.binCountMinimum;
    const double binCountMaximum = state.binCountMaximum;
    const double sizeMinimum = state.sizeMinimum;
    const double sizeMaximum = state.sizeMaximum;
    const double sizeLegendMax = state.sizeLegendMax;
    const double alphaMinimum = state.alphaMinimum;
    const double alphaMaximum = state.alphaMaximum;
    const QJsonObject& scale = state.scale;
    const QString colorGuideType = state.colorGuideType.toLower();
    const bool colorBinsGuide =
        colorGuideType == QLatin1String("guide_bins");
    const bool colorSteps =
        colorGuideType.contains(QLatin1String("step")) ||
        colorBinsGuide || scale.contains(QStringLiteral("bins"));
    const int colorBins = std::clamp(
        scale.value(QStringLiteral("bins")).toInt(5), 1, 20);
    const QJsonObject binColorScale = state.binColorScale;
    const QString& legendTitle = state.legendTitle;
    const QString& sizeLegendTitle = state.sizeLegendTitle;
    const QString& alphaLegendTitle = state.alphaLegendTitle;
    const QString& shapeLegendTitle = state.shapeLegendTitle;
    const QString& lineTypeLegendTitle = state.lineTypeLegendTitle;
    const QString& lineWidthLegendTitle = state.lineWidthLegendTitle;
    const QString& countLegendTitle = state.countLegendTitle;
    const QStringList& legendGroups = state.legendGroups;
    const QStringList& shapeLabels = state.shapeLabels;
    const QStringList& sizeManualLabels = state.sizeManualLabels;
    const QStringList& alphaManualLabels = state.alphaManualLabels;
    const QStringList& lineWidthManualLabels = state.lineWidthManualLabels;
    const QJsonArray& sizeManualValues = state.sizeManualValues;
    const QJsonArray& alphaManualValues = state.alphaManualValues;
    const QJsonArray& lineWidthManualValues = state.lineWidthManualValues;
    const QVector<int>& shapeCodes = state.shapeCodes;
    const QStringList& lineTypeLabels = state.lineTypeLabels;
    const QVector<int>& lineTypeStyles = state.lineTypeStyles;
    const QJsonObject lineWidthScale = state.lineWidthScale;
    const double lineWidthMinimum = state.lineWidthMinimum;
    const double lineWidthMaximum = state.lineWidthMaximum;
    const double lineWidthLegendMax = state.lineWidthLegendMax;
    const QVector<QColor>& palette = state.palette;
    const auto& sizeRadius = state.sizeRadius;
    const auto& alphaLevel = state.alphaLevel;

        int legendX = 0;
        int legendStartY = 0;
        int legendRight = 0;
        int titleWidth = 0;
        if (state.inside) {
            const double anchorX =
                plot.left() + state.anchorX * plot.width();
            const double anchorY =
                plot.top() + (1.0 - state.anchorY) * plot.height();
            legendX = int(anchorX - state.justX * legendPanel);
            legendStartY = int(anchorY -
                               (1.0 - state.justY) * legendHeight);
            legendX = std::clamp(legendX, int(plot.left()) + 4,
                                 std::max(int(plot.left()) + 4,
                                          int(plot.right()) - legendPanel - 4));
            legendStartY = std::clamp(
                legendStartY, int(plot.top()) + 4,
                std::max(int(plot.top()) + 4,
                         int(plot.bottom()) - legendHeight - 4));
            legendRight = legendX + legendPanel;
            titleWidth = legendPanel - 20;
        } else {
            legendX = legendLeft ? 10
                : (horizontalLegend ? int(plot.left())
                                    : int(plot.right() + 12 +
                                          secondarySpace));
            legendStartY = legendBottom
                ? int(plot.bottom()) + 4 + 2 * metrics.height()
                : (legendTop ? int(plot.top()) - legendHeight - 4
                             : int(plot.top()));
            legendRight = right - secondarySpace;
            titleWidth = horizontalLegend ? int(plot.width())
                : (legendLeft ? legendPanel - 20 : legendRight - 12);
        }
        QStringList requestedOrder;
        const QJsonValue orderValue = state.legendOrder;
        if (orderValue.isArray()) {
            for (const QJsonValue& value : orderValue.toArray())
                requestedOrder << value.toString().toLower();
        } else if (orderValue.isString()) {
            for (const QString& part :
                 orderValue.toString().split(QLatin1Char(',')))
                requestedOrder << part.trimmed().toLower();
        }
        const QStringList defaultOrder{
            QStringLiteral("color"), QStringLiteral("size"),
            QStringLiteral("alpha"), QStringLiteral("shape"),
            QStringLiteral("linetype"), QStringLiteral("linewidth"),
            QStringLiteral("count")};
        auto blockVisible = [&](const QString& name) {
            if (name == QLatin1String("color")) return hasColorLegend;
            if (name == QLatin1String("size")) return hasSizeLegend;
            if (name == QLatin1String("alpha")) return hasAlphaLegend;
            if (name == QLatin1String("shape")) return hasShapeLegend;
            if (name == QLatin1String("linetype")) return hasLineTypeLegend;
            if (name == QLatin1String("linewidth")) return hasLineWidthLegend;
            if (name == QLatin1String("count")) return hasCountLegend;
            return false;
        };
        auto blockHeight = [&](const QString& name) {
            if (name == QLatin1String("color")) {
                if (horizontalLegend) return colorBlockHeight;
                if (continuousColor) {
                    const int contentStart =
                        legendStartY + legendTitleHeight;
                    const int barHeight = qMax(30, qMin(120,
                        int((plot.height() -
                             (contentStart - plot.top())) / 2)));
                    return legendTitleHeight + barHeight + 6;
                }
                return legendTitleHeight +
                    std::min(8, int(legendGroups.size())) *
                        (metrics.height() + 3);
            }
            if (name == QLatin1String("size"))
                return sizeTitleHeight + (horizontalLegend
                    ? metrics.height() : 3 * (metrics.height() + 3));
            if (name == QLatin1String("alpha"))
                return alphaTitleHeight + (horizontalLegend
                    ? metrics.height() : 3 * (metrics.height() + 3));
            if (name == QLatin1String("shape"))
                return shapeTitleHeight + (horizontalLegend
                    ? std::max(1, shapeRows) * (metrics.height() + 3)
                    : std::min(8, int(shapeLabels.size())) *
                          (metrics.height() + 3));
            if (name == QLatin1String("linetype"))
                return lineTypeTitleHeight + (horizontalLegend
                    ? std::max(1, lineTypeRows) * (metrics.height() + 3)
                    : std::min(8, int(lineTypeLabels.size())) *
                          (metrics.height() + 3));
            if (name == QLatin1String("linewidth"))
                return lineWidthTitleHeight + (horizontalLegend
                    ? metrics.height() : 3 * (metrics.height() + 3));
            if (name == QLatin1String("count"))
                return countTitleHeight + (horizontalLegend
                    ? 10 + metrics.height() + 2 : 70);
            return 0;
        };
        QStringList resolvedOrder;
        for (const QString& name : requestedOrder) {
            if (blockVisible(name) && !resolvedOrder.contains(name))
                resolvedOrder << name;
        }
        for (const QString& name : defaultOrder) {
            if (blockVisible(name) && !resolvedOrder.contains(name))
                resolvedOrder << name;
        }
        int blockCount = 0;
        int fixedHeight = 0;
        int gradientCount = 0;
        for (const QString& name : resolvedOrder) {
            ++blockCount;
            const bool gradient = !horizontalLegend &&
                ((name == QLatin1String("color") && continuousColor) ||
                 name == QLatin1String("count"));
            if (gradient)
                ++gradientCount;
            else
                fixedHeight += blockHeight(name);
        }
        const int gradientHeight = gradientCount > 0
            ? std::max(36, (int(plot.height()) - fixedHeight -
                            legendGap * std::max(0, blockCount - 1)) /
                               gradientCount)
            : 0;
        auto finalHeight = [&](const QString& name) {
            const bool gradient = !horizontalLegend &&
                ((name == QLatin1String("color") && continuousColor) ||
                 name == QLatin1String("count"));
            return gradient ? gradientHeight : blockHeight(name);
        };
        auto drawManualKeys = [&](int startY, const QStringList& labels,
                                  const QJsonArray& values, int kind,
                                  int* endY) {
            const int count = std::min(8, int(values.size()));
            const int cols = horizontalLegend
                ? std::max(1, int(plot.width()) / 110) : 1;
            const int rows = (count + cols - 1) / cols;
            const int entryWidth = horizontalLegend
                ? std::max(90, int(plot.width()) / std::max(1, cols))
                : titleWidth;
            for (int i = 0; i < count; ++i) {
                const int index = reverse ? count - 1 - i : i;
                const double value = values.at(index).toDouble();
                const QString label = labels.value(
                    index, QString::number(value, 'g', 4));
                const int col = i % cols;
                const int row = i / cols;
                const int x = horizontalLegend
                    ? legendX + col * entryWidth : legendX;
                const int y = startY + row * (metrics.height() + 3);
                const double middle = y + metrics.height() / 2.0;
                if (kind == 0) {
                    const double radius =
                        std::clamp(value / 2.0, 2.0, 20.0);
                    QColor bubble = ink;
                    bubble.setAlphaF(0.35);
                    painter.setPen(QPen(ink, 1));
                    painter.setBrush(bubble);
                    painter.drawEllipse(QPointF(x + radius + 4, middle),
                                        radius, radius);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(x + radius * 2 + 10, y,
                               entryWidth - radius * 2 - 12,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(
                            label, Qt::ElideRight,
                            qMax(8, entryWidth - int(radius * 2) - 12)));
                } else if (kind == 1) {
                    QColor bubble = ink;
                    bubble.setAlphaF(std::clamp(value, 0.02, 1.0));
                    painter.setPen(QPen(ink, 1));
                    painter.setBrush(bubble);
                    painter.drawEllipse(QPointF(x + 9, middle), 5, 5);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(x + 20, y, entryWidth - 22,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(label, Qt::ElideRight,
                                           qMax(8, entryWidth - 22)));
                } else {
                    painter.setPen(QPen(
                        keyOverride.isValid() ? keyOverride : ink,
                        std::clamp(value, 0.2, 12.0), Qt::SolidLine,
                        Qt::RoundCap));
                    painter.drawLine(QPointF(x + 4, middle),
                                     QPointF(x + 34, middle));
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(x + 40, y, entryWidth - 42,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(label, Qt::ElideRight,
                                           qMax(8, entryWidth - 42)));
                }
            }
            *endY = startY + rows * (metrics.height() + 3);
        };
        QHash<QString, int> blockStart;
        int cursorY = legendStartY;
        for (const QString& name : resolvedOrder) {
            blockStart[name] = cursorY;
            cursorY += finalHeight(name) + legendGap;
        }
        if (background.isValid() && !resolvedOrder.isEmpty()) {
            const int top = legendStartY - 6;
            const int bottom = std::max(legendStartY,
                cursorY - legendGap) + 6;
            painter.fillRect(QRectF(legendX - 8 - legendMargin,
                                    top - legendMargin,
                                    legendRight - legendX + 14 +
                                        2 * legendMargin,
                                    bottom - top + 2 * legendMargin),
                             background);
        }
        int legendY = blockStart.value(QStringLiteral("color"),
                                       legendStartY);
        int colorEndY = legendStartY;
        int sizeEndY = legendStartY;
        int alphaEndY = legendStartY;
        if (hasColorLegend) {
            if (!legendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(titleInk);
                painter.drawText(
                    QRectF(legendX, legendY, titleWidth, metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(legendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                legendY += metrics.height() + 3;
            }
            auto* scaleExtension = findScaleExtension(
                scale.value(QStringLiteral("extension")).toString());
            const bool customGuide =
                scaleExtension && scaleExtension->paintsGuide();
            if (customGuide) {
                const int guideStart =
                    blockStart.value(QStringLiteral("color"), legendStartY);
                const int guideHeight = std::max(
                    20, finalHeight(QStringLiteral("color")) -
                            (legendY - guideStart) - 4);
                const QRectF guideRect(
                    legendX, legendY,
                    horizontalLegend
                        ? plot.width()
                        : std::max(40, titleWidth),
                    guideHeight);
                QString guideError;
                if (!scaleExtension->paintGuide(painter, guideRect, scale,
                                                &guideError)) {
                    painter.setPen(ink);
                    painter.drawText(
                        guideRect, Qt::AlignCenter,
                        guideError.isEmpty()
                            ? QStringLiteral("custom guide")
                            : guideError);
                }
                colorEndY = int(guideRect.bottom()) + 4;
            } else if (horizontalLegend) {
                if (continuousColor) {
                    const int barWidth = qMax(1, int(plot.width()));
                    const int barHeight = 10;
                    if (colorSteps) {
                        const double block = double(barWidth) / colorBins;
                        for (int i = 0; i < colorBins; ++i) {
                            double t = (i + 0.5) / colorBins;
                            if (reverse) t = 1.0 - t;
                            painter.fillRect(
                                QRectF(legendX + i * block, legendY,
                                       std::ceil(block), barHeight),
                                gradientColor(
                                    colorMinimum +
                                        (colorMaximum - colorMinimum) * t,
                                    colorMinimum, colorMaximum, scale));
                        }
                    } else {
                        for (int i = 0; i < barWidth; ++i) {
                            double t = double(i) / qMax(1, barWidth - 1);
                            if (reverse) t = 1.0 - t;
                            painter.setPen(gradientColor(
                                colorMinimum +
                                    (colorMaximum - colorMinimum) * t,
                                colorMinimum, colorMaximum, scale));
                            painter.drawLine(QPointF(legendX + i, legendY),
                                             QPointF(legendX + i,
                                                     legendY + barHeight));
                        }
                    }
                    painter.setPen(ink);
                    const double colorSpan = colorMaximum - colorMinimum;
                    if (colorBinsGuide) {
                        const double block =
                            double(barWidth) / colorBins;
                        const int labelStep = std::max(
                            1, int(std::ceil(48.0 / std::max(1.0, block))));
                        for (int i = 0; i < colorBins; i += labelStep) {
                            double a = double(i) / colorBins;
                            double b = double(i + 1) / colorBins;
                            if (reverse) { a = 1.0 - a; b = 1.0 - b; }
                            const double v1 =
                                colorMinimum + colorSpan * a;
                            const double v2 =
                                colorMinimum + colorSpan * b;
                            const QString label =
                                format(std::min(v1, v2), colorSpan) +
                                QStringLiteral("\u2013") +
                                format(std::max(v1, v2), colorSpan);
                            painter.drawText(
                                QRectF(legendX + i * block,
                                       legendY + barHeight + 2, block,
                                       metrics.height()),
                                Qt::AlignHCenter | Qt::AlignTop,
                                metrics.elidedText(label, Qt::ElideRight,
                                                   qMax(8, int(block))));
                        }
                    } else {
                        painter.drawText(
                            QRectF(legendX, legendY + barHeight + 2, 80,
                                   metrics.height()),
                            Qt::AlignLeft | Qt::AlignTop,
                            format(reverse ? colorMaximum : colorMinimum,
                                   colorSpan));
                        painter.drawText(
                            QRectF(legendX + barWidth - 80,
                                   legendY + barHeight + 2, 80,
                                   metrics.height()),
                            Qt::AlignRight | Qt::AlignTop,
                            format(reverse ? colorMinimum : colorMaximum,
                                   colorSpan));
                    }
                } else {
                    const int count = std::min(8, int(legendGroups.size()));
                    for (int i = 0; i < count; ++i) {
                        const int index = reverse ? count - 1 - i : i;
                        const int col = i % legendColumns;
                        const int row = i / legendColumns;
                        const int ex =
                            int(plot.left()) + col * legendEntryWidth;
                        const int ey =
                            legendY + row * (metrics.height() + 3);
                        drawLegendKey(
                            QPointF(ex + 5,
                                    ey + metrics.height() / 2.0),
                            keySizeOverride > 0.0
                                ? keySizeOverride * keyScale / 2.0
                                : 4 * keyScale,
                            palette[index % palette.size()]);
                        painter.setPen(ink);
                        painter.drawText(
                            QRectF(ex + 14, ey, legendEntryWidth - 16,
                                   metrics.height()),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            metrics.elidedText(
                                legendGroups[index], Qt::ElideRight,
                                qMax(8, legendEntryWidth - 18)));
                    }
                }
                colorEndY = legendStartY + colorBlockHeight;
            } else if (continuousColor) {
                const int colorStart = blockStart.value(
                    QStringLiteral("color"), legendStartY);
                const int barHeight = std::max(
                    20, finalHeight(QStringLiteral("color")) -
                            (legendY - colorStart) - 6);
                if (colorSteps) {
                    const double block = double(barHeight) / colorBins;
                    for (int i = 0; i < colorBins; ++i) {
                        double t = (i + 0.5) / colorBins;
                        if (!reverse) t = 1.0 - t;
                        painter.fillRect(
                            QRectF(legendX, legendY + i * block, 10,
                                   std::ceil(block)),
                            gradientColor(
                                colorMinimum +
                                    (colorMaximum - colorMinimum) * t,
                                colorMinimum, colorMaximum, scale));
                    }
                } else {
                    for (int i = 0; i < barHeight; ++i) {
                        const double t =
                            1.0 - double(i) / qMax(1, barHeight - 1);
                        painter.setPen(gradientColor(
                            colorMinimum +
                                (colorMaximum - colorMinimum) * t,
                            colorMinimum, colorMaximum, scale));
                        painter.drawLine(QPointF(legendX, legendY + i),
                                         QPointF(legendX + 10, legendY + i));
                    }
                }
                const int labelWidth =
                    legendLeft ? legendPanel - 20 : legendRight - 20;
                painter.setPen(ink);
                const double colorSpan = colorMaximum - colorMinimum;
                if (colorBinsGuide) {
                    const double block = double(barHeight) / colorBins;
                    const int labelStep = std::max(
                        1, int(std::ceil((metrics.height() + 1) /
                                         std::max(1.0, block))));
                    for (int i = 0; i < colorBins; i += labelStep) {
                        double a = double(i) / colorBins;
                        double b = double(i + 1) / colorBins;
                        if (!reverse) { a = 1.0 - a; b = 1.0 - b; }
                        const double v1 = colorMinimum + colorSpan * a;
                        const double v2 = colorMinimum + colorSpan * b;
                        const QString label =
                            format(std::min(v1, v2), colorSpan) +
                            QStringLiteral("\u2013") +
                            format(std::max(v1, v2), colorSpan);
                        painter.drawText(
                            QRectF(legendX + 16, legendY + i * block,
                                   labelWidth, block),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            metrics.elidedText(label, Qt::ElideRight,
                                               qMax(8, labelWidth - 2)));
                    }
                } else {
                    painter.drawText(
                        QRectF(legendX + 16, legendY, labelWidth,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(reverse ? colorMinimum : colorMaximum,
                               colorSpan));
                    painter.drawText(
                        QRectF(legendX + 16,
                               legendY + barHeight - metrics.height(),
                               labelWidth, metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(reverse ? colorMaximum : colorMinimum,
                               colorSpan));
                }
                colorEndY = legendY + barHeight + 6;
            } else {
                const int count = qMin(8, int(legendGroups.size()));
                const int cols = std::max(1, legendColumns);
                const int rows = std::max(1, legendRows);
                const int entryWidth = std::max(
                    30, (legendLeft ? legendPanel - 20
                                    : legendRight - 18) / cols);
                for (int i = 0; i < count; ++i) {
                    const int index = reverse ? count - 1 - i : i;
                    const int col = i % cols;
                    const int row = i / cols;
                    const int ex = legendX + col * entryWidth;
                    const int ey = legendY + row * (metrics.height() + 3);
                    drawLegendKey(
                        QPointF(ex + 5, ey + metrics.height() / 2.0),
                        keySizeOverride > 0.0
                            ? keySizeOverride * keyScale / 2.0
                            : 4 * keyScale,
                        palette[index % palette.size()]);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(ex + 14, ey, entryWidth - 2,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        metrics.elidedText(
                            legendGroups[index], Qt::ElideRight,
                            qMax(8, entryWidth - 16)));
                }
                colorEndY = legendY + rows * (metrics.height() + 3);
            }
        }
        sizeEndY = colorEndY;
        if (hasSizeLegend) {
            int sizeY = blockStart.value(QStringLiteral("size"),
                                         legendStartY);
            if (!sizeLegendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(titleInk);
                painter.drawText(
                    QRectF(legendX, sizeY, titleWidth, metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(sizeLegendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                sizeY += metrics.height() + 3;
            }
            if (!sizeManualValues.isEmpty()) {
                drawManualKeys(sizeY, sizeManualLabels, sizeManualValues, 0,
                               &sizeEndY);
            } else {
            const double values[3] = {
                sizeMinimum, (sizeMinimum + sizeMaximum) / 2.0,
                sizeMaximum};
            if (horizontalLegend) {
                const int entryWidth =
                    qMax(80, int(plot.width()) / 3);
                for (int i = 0; i < 3; ++i) {
                    const double value = values[reverse ? 2 - i : i];
                    const double radius =
                        sizeRadius(value, sizeLegendMax);
                    const double centerX =
                        legendX + i * entryWidth + radius + 4;
                    const double centerY =
                        sizeY + metrics.height() / 2.0;
                    painter.setPen(QPen(ink, 1));
                    QColor bubble = ink;
                    bubble.setAlphaF(0.35);
                    painter.setBrush(bubble);
                    painter.drawEllipse(QPointF(centerX, centerY),
                                        radius, radius);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(centerX + radius + 4, sizeY, 60,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(value,
                               sizeMaximum - sizeMinimum));
                }
            } else {
                for (int i = 0; i < 3; ++i) {
                    const double value = values[reverse ? 2 - i : i];
                    const double radius =
                        sizeRadius(value, sizeLegendMax);
                    const double rowY =
                        sizeY + i * (metrics.height() + 3);
                    const double centerX = legendX + 4 + radius;
                    const double centerY =
                        rowY + metrics.height() / 2.0;
                    painter.setPen(QPen(ink, 1));
                    QColor bubble = ink;
                    bubble.setAlphaF(0.35);
                    painter.setBrush(bubble);
                    painter.drawEllipse(QPointF(centerX, centerY),
                                        radius, radius);
                    painter.setPen(ink);
                    painter.drawText(
                        QRectF(legendX + 10 + radius * 2, rowY,
                               titleWidth - radius * 2 - 10,
                               metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(values[i],
                               sizeMaximum - sizeMinimum));
                }
            }
            sizeEndY = sizeY + (horizontalLegend
                ? metrics.height() : 3 * (metrics.height() + 3));
            }
            painter.setFont(font);
        }
        alphaEndY = sizeEndY;
        if (hasAlphaLegend) {
            int alphaY = blockStart.value(QStringLiteral("alpha"),
                                          legendStartY);
            if (!alphaLegendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(ink);
                painter.drawText(
                    QRectF(legendX, alphaY, titleWidth,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(alphaLegendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                alphaY += metrics.height() + 3;
            }
            if (!alphaManualValues.isEmpty()) {
                drawManualKeys(alphaY, alphaManualLabels, alphaManualValues,
                               1, &alphaEndY);
            } else {
            const double values[3] = {
                alphaMinimum, (alphaMinimum + alphaMaximum) / 2.0,
                alphaMaximum};
            const int entryWidth = qMax(80, int(plot.width()) / 3);
            for (int i = 0; i < 3; ++i) {
                const double opacity = alphaLevel(values[i]);
                const double radius = 5.0 * keyScale;
                const double centerX = horizontalLegend
                    ? legendX + i * entryWidth + radius + 4
                    : legendX + 4 + radius;
                const double centerY = horizontalLegend
                    ? alphaY + metrics.height() / 2.0
                    : alphaY + i * (metrics.height() + 3) +
                          metrics.height() / 2.0;
                QColor bubble = ink;
                bubble.setAlphaF(opacity);
                painter.setPen(QPen(ink, 1));
                painter.setBrush(bubble);
                painter.drawEllipse(QPointF(centerX, centerY), radius,
                                    radius);
                painter.setPen(ink);
                const QRectF textRect = horizontalLegend
                    ? QRectF(centerX + radius + 4, alphaY, 60,
                             metrics.height())
                    : QRectF(centerX + radius + 4,
                             alphaY + i * (metrics.height() + 3),
                             titleWidth - 20, metrics.height());
                painter.drawText(
                    textRect, Qt::AlignLeft | Qt::AlignVCenter,
                    format(values[i], alphaMaximum - alphaMinimum));
            }
            alphaEndY = alphaY +
                (horizontalLegend ? metrics.height()
                                  : 3 * (metrics.height() + 3));
            }
            painter.setFont(font);
        }
        int shapeEndY = alphaEndY;
        if (hasShapeLegend) {
            int shapeY = blockStart.value(QStringLiteral("shape"),
                                          legendStartY);
            if (!shapeLegendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(titleInk);
                painter.drawText(
                    QRectF(legendX, shapeY, titleWidth,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(shapeLegendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                shapeY += metrics.height() + 3;
            }
            const int count = std::min(8, int(shapeLabels.size()));
            for (int i = 0; i < count; ++i) {
                const int index = reverse ? count - 1 - i : i;
                const int col = horizontalLegend ? i % shapeColumns : 0;
                const int row = horizontalLegend ? i / shapeColumns : i;
                const int ex = horizontalLegend
                    ? int(plot.left()) + col * shapeEntryWidth
                    : legendX;
                const int ey =
                    shapeY + row * (metrics.height() + 3);
                drawPointMarker(
                    painter, QPointF(ex + 8, ey + metrics.height() / 2.0),
                    shapeCodes.value(index,
                        kLegendShapes[index % kLegendShapeCount]),
                    keyOverride.isValid() ? keyOverride : ink,
                    keySizeOverride > 0.0 ? keySizeOverride * keyScale / 2.0
                                          : 4.5);
                painter.setPen(ink);
                const int labelWidth = horizontalLegend
                    ? shapeEntryWidth - 20 : titleWidth - 18;
                painter.drawText(
                    QRectF(ex + 18, ey, labelWidth,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(shapeLabels[index], Qt::ElideRight,
                                       qMax(8, labelWidth - 2)));
            }
            shapeEndY = shapeY +
                (horizontalLegend
                     ? std::max(1, shapeRows) * (metrics.height() + 3)
                     : std::min(8, int(shapeLabels.size())) *
                           (metrics.height() + 3));
            painter.setFont(font);
        }
        if (hasLineTypeLegend) {
            int lineY = blockStart.value(QStringLiteral("linetype"),
                                         legendStartY);
            if (!lineTypeLegendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(titleInk);
                painter.drawText(
                    QRectF(legendX, lineY, titleWidth, metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(lineTypeLegendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                lineY += metrics.height() + 3;
            }
            const int count = std::min(8, int(lineTypeLabels.size()));
            for (int i = 0; i < count; ++i) {
                const int index = reverse ? count - 1 - i : i;
                const int col = horizontalLegend ? i % lineTypeColumns : 0;
                const int row = horizontalLegend ? i / lineTypeColumns : i;
                const int ex = horizontalLegend
                    ? int(plot.left()) + col * lineTypeEntryWidth
                    : legendX;
                const int ey = lineY + row * (metrics.height() + 3);
                const double middle = ey + metrics.height() / 2.0;
                painter.setPen(QPen(ink, 2.0,
                                    Qt::PenStyle(lineTypeStyles.value(i, 1))));
                painter.drawLine(QPointF(ex + 4, middle),
                                 QPointF(ex + 24, middle));
                painter.setPen(ink);
                const int labelWidth = horizontalLegend
                    ? lineTypeEntryWidth - 30 : titleWidth - 28;
                painter.drawText(
                    QRectF(ex + 30, ey, labelWidth, metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(lineTypeLabels[index], Qt::ElideRight,
                                       qMax(8, labelWidth - 2)));
            }
            painter.setFont(font);
        }
        if (hasLineWidthLegend) {
            int widthY = blockStart.value(QStringLiteral("linewidth"),
                                          legendStartY);
            if (!lineWidthLegendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(titleInk);
                painter.drawText(
                    QRectF(legendX, widthY, titleWidth, metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(lineWidthLegendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                widthY += metrics.height() + 3;
            }
            if (!lineWidthManualValues.isEmpty()) {
                int widthEndY = 0;
                drawManualKeys(widthY, lineWidthManualLabels,
                               lineWidthManualValues, 2, &widthEndY);
            } else {
            const QJsonArray range =
                lineWidthScale.value(QStringLiteral("range")).toArray();
            const bool haveRange = range.size() >= 2;
            double rangeLow = 0.8;
            double rangeHigh = 4.0;
            if (haveRange) {
                rangeLow = std::max(0.0, range.at(0).toDouble());
                rangeHigh = std::max(rangeLow, range.at(1).toDouble());
            } else if (lineWidthLegendMax > 0.0) {
                rangeHigh = lineWidthLegendMax;
                rangeLow = std::max(0.4, rangeHigh * 0.35);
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
            auto mappedWidth = [&](double value) {
                double t = high > low ? (value - low) / (high - low) : 0.5;
                t = std::clamp(t, 0.0, 1.0);
                return rangeLow + (rangeHigh - rangeLow) * t;
            };
            const double values[3] = {
                lineWidthMinimum,
                (lineWidthMinimum + lineWidthMaximum) / 2.0,
                lineWidthMaximum};
            const int entryWidth = qMax(80, int(plot.width()) / 3);
            for (int i = 0; i < 3; ++i) {
                const double value = values[reverse ? 2 - i : i];
                const int ex = horizontalLegend
                    ? legendX + i * entryWidth : legendX;
                const int ey = horizontalLegend
                    ? widthY
                    : widthY + i * (metrics.height() + 3);
                const double middle = ey + metrics.height() / 2.0;
                painter.setPen(QPen(keyOverride.isValid() ? keyOverride : ink,
                                    keySizeOverride > 0.0 ? keySizeOverride
                                                          : mappedWidth(value),
                                    Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(ex + 4, middle),
                                 QPointF(ex + 34, middle));
                painter.setPen(ink);
                painter.drawText(
                    QRectF(ex + 40, ey,
                           horizontalLegend ? entryWidth - 42
                                            : titleWidth - 38,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    format(value, lineWidthMaximum - lineWidthMinimum));
            }
            }
            painter.setFont(font);
        }
        if (hasCountLegend) {
            int countY = blockStart.value(QStringLiteral("count"),
                                          legendStartY);
            if (!countLegendTitle.isEmpty()) {
                QFont titleFont = font;
                titleFont.setBold(true);
                if (legendTitleSize > 0)
                    titleFont.setPointSize(legendTitleSize);
                painter.setFont(titleFont);
                painter.setPen(ink);
                painter.drawText(
                    QRectF(legendX, countY, titleWidth,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    metrics.elidedText(countLegendTitle, Qt::ElideRight,
                                       qMax(10, titleWidth - 4)));
                painter.setFont(font);
                countY += metrics.height() + 3;
            }
            const double countLow = binCountMaximum > binCountMinimum
                ? binCountMinimum : 0.0;
            if (horizontalLegend) {
                const int barWidth = std::min(int(plot.width()), 240);
                const int barHeight = 10;
                for (int i = 0; i < barWidth; ++i) {
                    const double t = double(i) / qMax(1, barWidth - 1);
                    painter.setPen(gradientColor(
                        countLow +
                            (binCountMaximum - countLow) * t,
                        countLow, binCountMaximum, binColorScale));
                    painter.drawLine(QPointF(legendX + i, countY),
                                     QPointF(legendX + i,
                                             countY + barHeight));
                }
                painter.setPen(ink);
                painter.drawText(
                    QRectF(legendX, countY + barHeight + 2, 80,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignTop,
                    format(countLow, binCountMaximum - countLow));
                painter.drawText(
                    QRectF(legendX + barWidth - 80,
                           countY + barHeight + 2, 80,
                           metrics.height()),
                    Qt::AlignRight | Qt::AlignTop,
                    format(binCountMaximum,
                           binCountMaximum - countLow));
            } else {
                const int countStart = blockStart.value(
                    QStringLiteral("count"), legendStartY);
                const int barHeight = std::max(
                    20, finalHeight(QStringLiteral("count")) -
                            (countY - countStart) - 6);
                for (int i = 0; i < barHeight; ++i) {
                    const double t =
                        1.0 - double(i) / qMax(1, barHeight - 1);
                    painter.setPen(gradientColor(
                        countLow +
                            (binCountMaximum - countLow) * t,
                        countLow, binCountMaximum, binColorScale));
                    painter.drawLine(QPointF(legendX, countY + i),
                                     QPointF(legendX + 12, countY + i));
                }
                painter.setPen(ink);
                const int labelWidth = titleWidth - 16;
                for (int i = 0; i < 3; ++i) {
                    const double t = i / 2.0;
                    const double value =
                        countLow + (binCountMaximum - countLow) * t;
                    painter.drawText(
                        QRectF(legendX + 16,
                               countY + (barHeight - metrics.height()) *
                                            (1.0 - t),
                               labelWidth, metrics.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        format(value, binCountMaximum - countLow));
                }
            }
            painter.setFont(font);
        }
}

} // namespace ggnative
