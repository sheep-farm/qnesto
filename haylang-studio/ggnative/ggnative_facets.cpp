// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_facets.h"

#include "ggnative_util.h"

#include <QDate>
#include <QFontMetrics>
#include <QHash>
#include <QJsonArray>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <functional>
#include <cmath>

namespace ggnative {

namespace {
QStringList facetVars(const QJsonValue& value) {
    QStringList vars;
    if (value.isString()) {
        const QString name = value.toString();
        if (!name.isEmpty()) vars << name;
    } else if (value.isArray()) {
        for (const QJsonValue& entry : value.toArray()) {
            const QString name = entry.toString();
            if (!name.isEmpty()) vars << name;
        }
    }
    return vars;
}

QString facetLabel(const QStringList& vars, const QStringList& values,
                   const QString& labeller) {
    const bool both = labeller == QLatin1String("label_both");
    QStringList parts;
    for (int i = 0; i < values.size(); ++i) {
        if (both && i < vars.size())
            parts << vars[i] + QStringLiteral(": ") + values[i];
        else
            parts << values[i];
    }
    return parts.join(QStringLiteral(" / "));
}

QColor facetBackground(const QJsonValue& value) {
    if (value.isString()) return QColor(value.toString());
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        QColor color(object.value(QStringLiteral("fill")).toString());
        if (!color.isValid())
            color = QColor(object.value(QStringLiteral("color")).toString());
        return color;
    }
    return QColor();
}

QColor facetFill(const QJsonValue& value) {
    if (value.isString()) return QColor(value.toString());
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        QColor color(object.value(QStringLiteral("fill")).toString());
        if (!color.isValid())
            color = QColor(object.value(QStringLiteral("color")).toString());
        return color;
    }
    return QColor();
}

void drawFacetStrip(QPainter& painter, const QRectF& rect,
                    const QString& label, const QJsonObject& spec,
                    bool dark, bool vertical) {
    const QJsonObject labs = spec.value(QStringLiteral("labs")).toObject();
    QColor background = facetFill(
        labs.value(QStringLiteral("strip.background")));
    if (!background.isValid())
        background = dark ? QColor("#3a3a3a") : QColor("#d9d9d9");
    QColor text = facetFill(labs.value(QStringLiteral("strip.text")));
    if (!text.isValid()) text = dark ? QColor("#d4d4d4") : QColor("#222222");
    painter.fillRect(rect, background);
    QFont font = painter.font();
    font.setBold(true);
    const int baseSize = spec.value(QStringLiteral("baseSize")).toInt(11);
    font.setPointSize(baseSize + 1);
    painter.setFont(font);
    painter.setPen(text);
    const QFontMetrics metrics(font);
    if (vertical) {
        painter.save();
        painter.translate(rect.center());
        painter.rotate(-90);
        painter.drawText(
            QRectF(-rect.height() / 2.0, -rect.width() / 2.0,
                   rect.height(), rect.width()),
            Qt::AlignCenter,
            metrics.elidedText(label, Qt::ElideRight,
                               std::max(10, int(rect.height()) - 8)));
        painter.restore();
    } else {
        painter.drawText(
            rect.adjusted(6, 0, -6, 0),
            Qt::AlignLeft | Qt::AlignVCenter,
            metrics.elidedText(label, Qt::ElideRight,
                               std::max(10, int(rect.width()) - 12)));
    }
}

bool facetGuideHidden(const QJsonObject& spec, const QString& key) {
    const QJsonObject guides = spec.value(QStringLiteral("guides")).toObject();
    QJsonValue value = guides.value(key);
    if (value.isUndefined())
        value = guides.value(key == QLatin1String("color")
                                 ? QStringLiteral("fill")
                                 : QStringLiteral("color"));
    if (value.isBool()) return !value.toBool();
    if (value.isString())
        return value.toString().compare(QLatin1String("none"),
                                        Qt::CaseInsensitive) == 0;
    if (value.isObject())
        return value.toObject().value(QStringLiteral("type")).toString() ==
               QLatin1String("none");
    const QJsonObject scales = spec.value(QStringLiteral("scales")).toObject();
    const QJsonObject aestheticScale = scales.value(key).toObject();
    const QJsonValue scaleGuide = aestheticScale.value(QStringLiteral("guide"));
    if (scaleGuide.isBool()) return !scaleGuide.toBool();
    return scaleGuide.toString().compare(QLatin1String("none"),
                                         Qt::CaseInsensitive) == 0;
}

void paintSharedFacetLegend(QPainter& painter, const QJsonObject& spec,
                            const QJsonArray& sourceColumns, int x, int y,
                            int width) {
    const QJsonObject aes = spec.value(QStringLiteral("aes")).toObject();
    QString key = QStringLiteral("color");
    QString column = columnName(aes, "color");
    if (column.isEmpty()) {
        key = QStringLiteral("fill");
        column = columnName(aes, "fill");
    }
    if (column.isEmpty()) return;
    QJsonArray values;
    for (const QJsonValue& entry : sourceColumns) {
        const QJsonObject columnObject = entry.toObject();
        if (columnObject.value(QStringLiteral("name")).toString() == column) {
            values = columnObject.value(QStringLiteral("values")).toArray();
            break;
        }
    }
    if (values.isEmpty()) return;
    const QJsonObject scales = spec.value(QStringLiteral("scales")).toObject();
    const QJsonObject scale = scales.value(key).toObject();
    QString title = spec.value(QStringLiteral("labs")).toObject()
                        .value(key).toString();
    if (title.isEmpty()) title = scale.value(QStringLiteral("title")).toString();
    if (title.isEmpty()) title = scale.value(QStringLiteral("name")).toString();
    if (title.isEmpty()) title = column;

    QFont font = painter.font();
    const int baseSize = spec.value(QStringLiteral("baseSize")).toInt(11);
    font.setPointSize(baseSize);
    painter.setFont(font);
    QFont titleFont = font;
    titleFont.setBold(true);
    const QColor ink = painter.pen().color();
    const int lineHeight = QFontMetrics(font).height() + 3;
    int cursorY = y;
    const QColor background = facetBackground(
        spec.value(QStringLiteral("labs")).toObject()
            .value(QStringLiteral("legend.background")));
    const bool gradient =
        scale.value(QStringLiteral("type")).toString() ==
        QLatin1String("gradient");
    QSet<QString> uniqueValues;
    for (const QJsonValue& value : values) {
        const QString text = value.toVariant().toString();
        if (!text.isEmpty()) uniqueValues.insert(text);
    }
    const int rows = gradient ? 1
                              : std::max(1, std::min(8, int(uniqueValues.size())));
    const int boxHeight = lineHeight * (rows + 1) + 8;
    if (background.isValid()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRect(QRectF(x - 6, cursorY - 6,
                                width + 12, boxHeight + 8));
    }
    if (!title.isEmpty()) {
        painter.setFont(titleFont);
        painter.setPen(ink);
        painter.drawText(QRectF(x, cursorY, width, lineHeight),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(titleFont).elidedText(
                             title, Qt::ElideRight, width));
        cursorY += lineHeight + 2;
        painter.setFont(font);
    }
    if (gradient) {
        double low = 0.0, high = 0.0;
        bool first = true;
        for (const QJsonValue& value : values) {
            double parsed = 0.0;
            if (!number(value, &parsed)) continue;
            if (first) { low = high = parsed; first = false; }
            else { low = std::min(low, parsed); high = std::max(high, parsed); }
        }
        const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
        if (limits.size() >= 2) {
            low = std::min(limits.at(0).toDouble(), limits.at(1).toDouble());
            high = std::max(limits.at(0).toDouble(), limits.at(1).toDouble());
        }
        const int barHeight = std::max(30, lineHeight * 4);
        for (int i = 0; i < barHeight; ++i) {
            const double t = 1.0 - double(i) / std::max(1, barHeight - 1);
            painter.setPen(gradientColor(low + (high - low) * t, low, high,
                                         scale));
            painter.drawLine(QPointF(x, cursorY + i),
                             QPointF(x + 12, cursorY + i));
        }
        painter.setPen(ink);
        painter.drawText(
            QRectF(x + 18, cursorY, width - 18, lineHeight),
            Qt::AlignLeft | Qt::AlignTop,
            format(high, high - low));
        painter.drawText(
            QRectF(x + 18, cursorY + barHeight - lineHeight, width - 18,
                   lineHeight),
            Qt::AlignLeft | Qt::AlignTop,
            format(low, high - low));
        return;
    }
    QStringList groups;
    for (const QJsonValue& value : values) {
        const QString text = value.toVariant().toString();
        if (!text.isEmpty() && !groups.contains(text)) groups << text;
    }
    std::sort(groups.begin(), groups.end());
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (!limits.isEmpty()) {
        QStringList ordered;
        for (const QJsonValue& value : limits) {
            const QString text = value.toVariant().toString();
            if (!text.isEmpty() && !ordered.contains(text)) ordered << text;
        }
        for (const QString& group : groups)
            if (!ordered.contains(group)) ordered << group;
        groups = ordered;
    }
    QVector<QColor> palette = defaultPalette();
    if (scale.value(QStringLiteral("type")).toString() ==
        QLatin1String("manual")) {
        QVector<QColor> manual;
        for (const QJsonValue& value :
             scale.value(QStringLiteral("values")).toArray()) {
            const QColor color(value.toString());
            if (color.isValid()) manual << color;
        }
        if (!manual.isEmpty()) palette = manual;
    } else if (scale.value(QStringLiteral("type")).toString() ==
               QLatin1String("brewer")) {
        palette = namedPalette(scale.value(QStringLiteral("palette"))
                                   .toString());
    }
    if (palette.isEmpty()) palette << QColor("#4e79a7");
    QStringList labels = groups;
    const QJsonArray configured = scale.value(QStringLiteral("labels")).toArray();
    if (configured.size() == groups.size())
        for (int i = 0; i < groups.size(); ++i)
            labels[i] = configured.at(i).toString();
    const int count = std::min(8, int(groups.size()));
    for (int i = 0; i < count; ++i) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette[i % palette.size()]);
        painter.drawEllipse(QPointF(x + 5, cursorY + lineHeight / 2.0),
                            4, 4);
        painter.setPen(ink);
        painter.drawText(QRectF(x + 14, cursorY, width - 14, lineHeight),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(font).elidedText(
                             labels.value(i), Qt::ElideRight, width - 14));
        cursorY += lineHeight;
    }
}

auto failFn(QString* error) {
    return [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
}
} // namespace

bool paintFacetWrap(QPainter& painter, const QJsonObject& spec,
                    const QJsonObject& data, const QSize& size, bool dark,
                    QString* error, const PaintCallback& paint) {
    auto fail = failFn(error);
    const QJsonObject facetSpec =
        spec.value(QStringLiteral("facet")).toObject();

            const QStringList byVars =
                facetVars(facetSpec.value(QStringLiteral("by")));
            if (byVars.isEmpty())
                return fail(QStringLiteral("ggnative: facet needs a column"));
            const QString labeller =
                facetSpec.value(QStringLiteral("labeller"))
                    .toString(QStringLiteral("label_value")).toLower();
            const QJsonArray sourceColumns = data.value(QStringLiteral("columns")).toArray();
            QVector<QJsonArray> byValues;
            for (const QString& by : byVars) {
                QJsonArray values;
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == by) {
                        values = column.value(QStringLiteral("values")).toArray();
                        break;
                    }
                }
                if (values.isEmpty())
                    return fail(QStringLiteral(
                                    "ggnative: facet column '%1' not found")
                                    .arg(by));
                byValues << values;
            }
            const bool dropFacets =
                facetSpec.value(QStringLiteral("drop")).toBool(true);
            QStringList keys;
            QHash<QString, QString> labels;
            QHash<QString, QVector<int>> selections;
            const QJsonArray providedKeys =
                facetSpec.value(QStringLiteral("keys")).toArray();
            if (!providedKeys.isEmpty()) {
                for (const QJsonValue& value : providedKeys) {
                    const QString key = value.toString();
                    if (!key.isEmpty() && !keys.contains(key)) {
                        keys << key;
                        labels[key] = key;
                        selections[key] = {};
                    }
                }
            } else if (!dropFacets && byVars.size() > 1) {
                QVector<QStringList> levels;
                for (const QJsonArray& array : byValues) {
                    QSet<QString> seen;
                    QStringList level;
                    for (const QJsonValue& value : array) {
                        const QString text = value.toVariant().toString();
                        if (text.isEmpty() || seen.contains(text)) continue;
                        seen.insert(text);
                        level << text;
                    }
                    std::sort(level.begin(), level.end());
                    levels << level;
                }
                QStringList current;
                std::function<void(int)> build = [&](int depth) {
                    if (depth == levels.size()) {
                        const QString key =
                            current.join(QStringLiteral("\x1f"));
                        keys << key;
                        labels[key] = facetLabel(byVars, current, labeller);
                        selections[key] = {};
                        return;
                    }
                    for (const QString& value : levels[depth]) {
                        current << value;
                        build(depth + 1);
                        current.removeLast();
                    }
                };
                build(0);
            }
            const int facetRows = byValues.isEmpty()
                ? 0 : byValues.first().size();
            for (int i = 0; i < facetRows; ++i) {
                QStringList values;
                for (const QJsonArray& array : byValues)
                    values << (i < array.size()
                                   ? array.at(i).toVariant().toString()
                                   : QString());
                const QString key = providedKeys.isEmpty()
                    ? values.join(QStringLiteral("\x1f"))
                    : values.join(QStringLiteral("\x1f"));
                QString displayKey = key;
                if (!providedKeys.isEmpty()) {
                    // The grid wrapper provides a single display column whose
                    // value is already the facet label.
                    displayKey = values.isEmpty() ? key : values.first();
                    if (!selections.contains(displayKey)) keys << displayKey;
                    labels[displayKey] = displayKey;
                    selections[displayKey] << i;
                    continue;
                }
                if (!selections.contains(key)) keys << key;
                labels[key] = facetLabel(byVars, values, labeller);
                selections[key] << i;
            }
            // Share ranges across panels unless the spec set explicit limits
            // or the facet asks for free scales.
            const QString facetScales =
                facetSpec.value(QStringLiteral("scales")).toString().toLower();
            const bool freeX = facetScales == QLatin1String("free") ||
                               facetScales == QLatin1String("free_x");
            const bool freeY = facetScales == QLatin1String("free") ||
                               facetScales == QLatin1String("free_y");
            const QJsonObject sharedAes = spec.value(QStringLiteral("aes")).toObject();
            const QString sharedX = columnName(sharedAes, "x");
            const QString sharedY = columnName(sharedAes, "y");
            const QJsonObject xScale = spec.value(QStringLiteral("xScale")).toObject();
            const QJsonObject yScale = spec.value(QStringLiteral("yScale")).toObject();
            const int sharedXTrans = transKind(xScale);
            const int sharedYTrans = transKind(yScale);
            const bool sharedXDate =
                xScale.value(QStringLiteral("type")).toString() == QLatin1String("date");
            const bool sharedYDate =
                yScale.value(QStringLiteral("type")).toString() == QLatin1String("date");
            double sharedXMin = 0.0, sharedXMax = 0.0;
            double sharedYMin = 0.0, sharedYMax = 0.0;
            bool haveSharedX = false, haveSharedY = false;
            auto sourceValues = [&](const QString& name) {
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == name)
                        return column.value(QStringLiteral("values")).toArray();
                }
                return QJsonArray();
            };
            const QJsonArray sharedXValues = sourceValues(sharedX);
            const QJsonArray sharedYValues = sourceValues(sharedY);
            bool sharedXCategorical = false;
            QStringList sharedCategories;
            if (!sharedXDate) {
                QString sharedXType;
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == sharedX)
                        sharedXType =
                            column.value(QStringLiteral("type")).toString().toLower();
                }
                int total = 0, numeric = 0;
                for (const QJsonValue& value : sharedXValues) {
                    double parsed = 0.0;
                    if (value.isNull() || value.isUndefined()) continue;
                    ++total;
                    if (number(value, &parsed)) ++numeric;
                }
                const bool declaredDiscrete = sharedXType == QLatin1String("string") ||
                                              sharedXType == QLatin1String("text") ||
                                              sharedXType == QLatin1String("category") ||
                                              sharedXType == QLatin1String("factor");
                const bool discreteScale =
                    xScale.value(QStringLiteral("type")).toString() ==
                    QLatin1String("discrete");
                sharedXCategorical = discreteScale || declaredDiscrete ||
                                     (total > 0 && numeric * 2 < total);
                if (sharedXCategorical) {
                    QSet<QString> seen;
                    for (const QJsonValue& value : sharedXValues) {
                        const QString key = value.toVariant().toString();
                        if (key.isEmpty() || seen.contains(key)) continue;
                        seen.insert(key);
                        sharedCategories << key;
                    }
                    std::sort(sharedCategories.begin(), sharedCategories.end());
                }
            }
            const QJsonArray sharedYMinValues = sourceValues(columnName(sharedAes, "ymin"));
            const QJsonArray sharedYMaxValues = sourceValues(columnName(sharedAes, "ymax"));
            for (int i = 0; i < sharedXValues.size() && i < sharedYValues.size(); ++i) {
                double x = 0.0, y = 0.0;
                const bool haveX = sharedXDate ? dateDays(sharedXValues.at(i), &x)
                                               : number(sharedXValues.at(i), &x);
                const bool haveY = sharedYDate ? dateDays(sharedYValues.at(i), &y)
                                               : number(sharedYValues.at(i), &y);
                if (!haveX || !haveY) continue;
                if ((sharedXTrans == 1 && x <= 0.0) || (sharedYTrans == 1 && y <= 0.0))
                    continue;
                x = transform(x, sharedXTrans);
                y = transform(y, sharedYTrans);
                if (!haveSharedX) { sharedXMin = sharedXMax = x; haveSharedX = true; }
                else { sharedXMin = std::min(sharedXMin, x); sharedXMax = std::max(sharedXMax, x); }
                if (!haveSharedY) { sharedYMin = sharedYMax = y; haveSharedY = true; }
                else { sharedYMin = std::min(sharedYMin, y); sharedYMax = std::max(sharedYMax, y); }
                double lo = 0.0, hi = 0.0;
                if (i < sharedYMinValues.size() && i < sharedYMaxValues.size() &&
                    number(sharedYMinValues.at(i), &lo) &&
                    number(sharedYMaxValues.at(i), &hi) &&
                    !(sharedYTrans == 1 && (lo <= 0.0 || hi <= 0.0))) {
                    sharedYMin = std::min(sharedYMin, transform(lo, sharedYTrans));
                    sharedYMax = std::max(sharedYMax, transform(hi, sharedYTrans));
                }
            }
            QJsonObject colorScales = spec.value(QStringLiteral("scales")).toObject();
            QString colorKey = QStringLiteral("color");
            QJsonObject sharedColorScale = colorScales.value(colorKey).toObject();
            if (sharedColorScale.isEmpty()) {
                colorKey = QStringLiteral("fill");
                sharedColorScale = colorScales.value(colorKey).toObject();
            }
            const bool sharedColorContinuous =
                sharedColorScale.value(QStringLiteral("type")).toString() ==
                QLatin1String("gradient");
            double sharedColorMin = 0.0, sharedColorMax = 0.0;
            bool haveSharedColor = false;
            if (sharedColorContinuous) {
                const QJsonObject facetAes = spec.value(QStringLiteral("aes")).toObject();
                QString colorName = columnName(facetAes, "color");
                if (colorName.isEmpty()) colorName = columnName(facetAes, "fill");
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() != colorName)
                        continue;
                    for (const QJsonValue& value :
                         column.value(QStringLiteral("values")).toArray()) {
                        double numberValue = 0.0;
                        if (!number(value, &numberValue)) continue;
                        if (!haveSharedColor) {
                            sharedColorMin = sharedColorMax = numberValue;
                            haveSharedColor = true;
                        } else {
                            sharedColorMin = std::min(sharedColorMin, numberValue);
                            sharedColorMax = std::max(sharedColorMax, numberValue);
                        }
                    }
                    break;
                }
            }

            bool sharedBars = false;
            for (const QJsonValue& entry : spec.value(QStringLiteral("layers")).toArray()) {
                const QString geom = entry.toObject().value(QStringLiteral("geom")).toString();
                if (geom == QLatin1String("bar") || geom == QLatin1String("col"))
                    sharedBars = true;
            }
            if (sharedBars && sharedYTrans == 0 && haveSharedY) {
                sharedYMin = std::min(sharedYMin, 0.0);
                sharedYMax = std::max(sharedYMax, 0.0);
            }
            auto sharedPad = [](double* lo, double* hi) {
                double span = *hi - *lo;
                if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
                *lo -= span * 0.05; *hi += span * 0.05;
            };
            if (haveSharedX) sharedPad(&sharedXMin, &sharedXMax);
            if (haveSharedY) sharedPad(&sharedYMin, &sharedYMax);

            const QJsonObject facetLegendAes =
                spec.value(QStringLiteral("aes")).toObject();
            QString sharedLegendKey = QStringLiteral("color");
            QString sharedLegendColumn = columnName(facetLegendAes, "color");
            if (sharedLegendColumn.isEmpty()) {
                sharedLegendKey = QStringLiteral("fill");
                sharedLegendColumn = columnName(facetLegendAes, "fill");
            }
            const QJsonObject sharedLabs =
                spec.value(QStringLiteral("labs")).toObject();
            QJsonValue legendPositionSetting =
                sharedLabs.value(QStringLiteral("legendPosition"));
            if (legendPositionSetting.isUndefined())
                legendPositionSetting =
                    sharedLabs.value(QStringLiteral("legend.position"));
            const bool sharedLegend =
                !sharedLegendColumn.isEmpty() &&
                legendPositionSetting.toString() != QLatin1String("none") &&
                !facetGuideHidden(spec, sharedLegendKey);
            const int legendReserve = sharedLegend ? 150 : 0;
            const int layoutWidth = size.width() - legendReserve;
            int ncol = facetSpec.value(QStringLiteral("ncol")).toInt(0);
            if (ncol <= 0)
                ncol = qMax(1, int(std::ceil(std::sqrt(double(keys.size())))));
            const int nrow = qMax(1, (keys.size() + ncol - 1) / ncol);
            const QJsonObject themeLabs =
                spec.value(QStringLiteral("labs")).toObject();
            const int gap = std::clamp(
                themeLabs.value(QStringLiteral("panel.spacing")).toInt(6),
                0, 40);
            auto layoutSizes = [&](const QString& key, int count,
                                   int available, QVector<int>* sizes,
                                   QVector<int>* offsets) {
                sizes->resize(count);
                offsets->resize(count);
                QVector<double> weights(count, 1.0);
                const QJsonArray configured =
                    facetSpec.value(key).toArray();
                if (configured.size() == count) {
                    bool valid = true;
                    for (int i = 0; i < count; ++i) {
                        weights[i] = configured.at(i).toDouble(1.0);
                        if (!(weights[i] > 0.0)) valid = false;
                    }
                    if (!valid)
                        for (int i = 0; i < count; ++i) weights[i] = 1.0;
                }
                double totalWeight = 0.0;
                for (double weight : weights) totalWeight += weight;
                if (totalWeight <= 0.0) totalWeight = count;
                const int minimum = key == QLatin1String("panelWidths")
                    ? 220 : 160;
                for (int i = 0; i < count; ++i)
                    (*sizes)[i] = std::max(
                        minimum, int(available * weights[i] / totalWeight));
                int used = 0;
                for (int size : *sizes) used += size;
                int excess = used - available;
                while (excess > 0) {
                    int largest = 0;
                    for (int i = 1; i < count; ++i)
                        if ((*sizes)[i] > (*sizes)[largest]) largest = i;
                    const int reducible =
                        (*sizes)[largest] - minimum;
                    if (reducible <= 0) break;
                    const int cut = std::min(excess, reducible);
                    (*sizes)[largest] -= cut;
                    excess -= cut;
                }
                int offset = 0;
                for (int i = 0; i < count; ++i) {
                    (*offsets)[i] = offset;
                    offset += (*sizes)[i] + gap;
                }
            };
            QVector<int> colWidths, colOffsets, rowHeights, rowOffsets;
            layoutSizes(QStringLiteral("panelWidths"), ncol,
                        layoutWidth - gap * (ncol - 1), &colWidths,
                        &colOffsets);
            layoutSizes(QStringLiteral("panelHeights"), nrow,
                        size.height() - gap * (nrow - 1), &rowHeights,
                        &rowOffsets);
            int minimumPanel = std::min(colWidths.value(0, 0),
                                        rowHeights.value(0, 0));
            for (int width : colWidths)
                minimumPanel = std::min(minimumPanel, width);
            for (int height : rowHeights)
                minimumPanel = std::min(minimumPanel, height);
            if (minimumPanel < 40)
                return fail(QStringLiteral("ggnative: facets need a larger panel"));
            const QString switchMode =
                facetSpec.value(QStringLiteral("switch")).toString().toLower();
            const bool stripBottom = switchMode == QLatin1String("x") ||
                                     switchMode == QLatin1String("both");
            const bool stripLeft = switchMode == QLatin1String("y") ||
                                   switchMode == QLatin1String("both");
            const bool stripRight =
                facetSpec.value(QStringLiteral("strip.position"))
                    .toString().toLower() == QLatin1String("right");
            QFont stripFont = painter.font();
            stripFont.setPointSize(spec.value(QStringLiteral("baseSize")).toInt(11));
            const int stripSize = QFontMetrics(stripFont).height() + 8;
            for (int index = 0; index < keys.size(); ++index) {
                const QString& key = keys[index];
                const QVector<int>& selected = selections[key];
                const bool emptyPanel = selected.isEmpty();
                QJsonArray columns;
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject source = entry.toObject();
                    const QJsonArray values = source.value(QStringLiteral("values")).toArray();
                    QJsonArray projected;
                    for (int row : selected) {
                        if (row >= 0 && row < values.size()) projected.append(values.at(row));
                    }
                    QJsonObject column = source;
                    column[QStringLiteral("values")] = projected;
                    columns.append(column);
                }
                QJsonObject subData{{"kind", "dataframe"}, {"n", selected.size()},
                                    {"columns", columns}};
                QJsonObject subSpec = spec;
                subSpec.remove(QStringLiteral("facet"));
                auto limitJson = [](double value, bool date, int kind) {
                    if (!date) return QJsonValue(untransform(value, kind));
                    return QJsonValue(QDate::fromJulianDay(qRound64(value))
                                          .toString(Qt::ISODate));
                };
                if (haveSharedX && !freeX &&
                    !xScale.contains(QStringLiteral("limits"))) {
                    QJsonObject scale = xScale;
                    scale[QStringLiteral("limits")] = QJsonArray{
                        limitJson(sharedXMin, sharedXDate, sharedXTrans),
                        limitJson(sharedXMax, sharedXDate, sharedXTrans)};
                    subSpec[QStringLiteral("xScale")] = scale;
                }
                if (haveSharedY && !freeY &&
                    !yScale.contains(QStringLiteral("limits"))) {
                    QJsonObject scale = yScale;
                    scale[QStringLiteral("limits")] = QJsonArray{
                        limitJson(sharedYMin, sharedYDate, sharedYTrans),
                        limitJson(sharedYMax, sharedYDate, sharedYTrans)};
                    subSpec[QStringLiteral("yScale")] = scale;
                }
                if (sharedColorContinuous && haveSharedColor &&
                    sharedColorMax > sharedColorMin) {
                    QJsonObject scales = subSpec.value(QStringLiteral("scales")).toObject();
                    QJsonObject scale = scales.value(colorKey).toObject();
                    scale[QStringLiteral("limits")] = QJsonArray{
                        sharedColorMin, sharedColorMax};
                    scales[colorKey] = scale;
                    subSpec[QStringLiteral("scales")] = scales;
                }
                if (sharedXCategorical && !freeX)
                    subSpec[QStringLiteral("xCategories")] =
                        QJsonArray::fromStringList(sharedCategories);
                QJsonObject labs = subSpec.value(QStringLiteral("labs")).toObject();
                if (stripBottom || stripLeft || stripRight) {
                    labs.remove(QStringLiteral("title"));
                    labs.remove(QStringLiteral("facetStrip"));
                } else {
                    labs[QStringLiteral("title")] = labels.value(key, key);
                    labs[QStringLiteral("facetStrip")] = true;
                }
                if (sharedLegend)
                    labs[QStringLiteral("legendPosition")] =
                        QStringLiteral("none");
                labs.remove(QStringLiteral("subtitle"));
                subSpec[QStringLiteral("labs")] = labs;
                const int col = index % ncol;
                const int row = index / ncol;
                const int cellWidth = colWidths.value(col, 80);
                const int cellHeight = rowHeights.value(row, 60);
                const int contentWidth = std::max(
                    40, cellWidth - (stripLeft ? stripSize : 0) -
                            (stripRight ? stripSize : 0));
                const int contentHeight =
                    std::max(40, cellHeight - (stripBottom ? stripSize : 0));
                painter.save();
                painter.translate(colOffsets.value(col, 0),
                                  rowOffsets.value(row, 0));
                if (!emptyPanel) {
                    painter.save();
                    if (stripLeft) painter.translate(stripSize, 0);
                    QString panelError;
                    const bool panelOk = paint(
                        painter, subSpec, subData,
                        QSize(contentWidth, contentHeight), dark, &panelError);
                    painter.restore();
                    if (!panelOk) {
                        painter.restore();
                        if (error) *error = panelError;
                        return false;
                    }
                } else {
                    painter.fillRect(QRectF(0, 0, cellWidth, cellHeight),
                                     dark ? QColor("#1e1e1e")
                                          : QColor("#ffffff"));
                }
                const QString stripLabel = labels.value(key, key);
                if (stripBottom || stripLeft || stripRight) {
                    if (stripBottom)
                        drawFacetStrip(
                            painter,
                            QRectF(stripLeft ? stripSize : 0, contentHeight,
                                   contentWidth, stripSize),
                            stripLabel, spec, dark, false);
                    if (stripLeft)
                        drawFacetStrip(
                            painter,
                            QRectF(0, 0, stripSize, contentHeight),
                            stripLabel, spec, dark, true);
                    if (stripRight)
                        drawFacetStrip(
                            painter,
                            QRectF(contentWidth, 0, stripSize,
                                   contentHeight),
                            stripLabel, spec, dark, true);
                } else if (emptyPanel) {
                    drawFacetStrip(painter,
                                   QRectF(0, 0, cellWidth, stripSize),
                                   stripLabel, spec, dark, false);
                }
                painter.restore();
            }
            if (sharedLegend)
                paintSharedFacetLegend(painter, spec, sourceColumns,
                                       layoutWidth + 12, 34,
                                       std::max(80, legendReserve - 24));
            return true;
    return true;
}

bool paintFacetGrid(QPainter& painter, const QJsonObject& spec,
                    const QJsonObject& data, const QSize& size, bool dark,
                    QString* error, const PaintCallback& paint) {
    auto fail = failFn(error);
    const QJsonObject facetSpec =
        spec.value(QStringLiteral("facet")).toObject();

            const QStringList rowVars =
                facetVars(facetSpec.value(QStringLiteral("rows")));
            const QStringList colVars =
                facetVars(facetSpec.value(QStringLiteral("cols")));
            const QString labeller =
                facetSpec.value(QStringLiteral("labeller"))
                    .toString(QStringLiteral("label_value")).toLower();
            const QJsonArray sourceColumns = data.value(QStringLiteral("columns")).toArray();
            auto sourceValues = [&](const QString& name) {
                for (const QJsonValue& entry : sourceColumns) {
                    const QJsonObject column = entry.toObject();
                    if (column.value(QStringLiteral("name")).toString() == name)
                        return column.value(QStringLiteral("values")).toArray();
                }
                return QJsonArray();
            };
            QVector<QJsonArray> rowValues, colValues;
            for (const QString& name : rowVars) {
                const QJsonArray values = sourceValues(name);
                if (values.isEmpty())
                    return fail(QStringLiteral(
                                    "ggnative: facet_grid column '%1' not found")
                                    .arg(name));
                rowValues << values;
            }
            for (const QString& name : colVars) {
                const QJsonArray values = sourceValues(name);
                if (values.isEmpty())
                    return fail(QStringLiteral(
                                    "ggnative: facet_grid column '%1' not found")
                                    .arg(name));
                colValues << values;
            }
            if (rowVars.isEmpty() && colVars.isEmpty())
                return fail(QStringLiteral("ggnative: facet_grid columns not found"));
            QStringList rowKeys, colKeys;
            QVector<QString> rowOf, colOf;
            int rowCount = 0;
            for (const QJsonArray& values : rowValues)
                rowCount = std::max(rowCount, int(values.size()));
            for (const QJsonArray& values : colValues)
                rowCount = std::max(rowCount, int(values.size()));
            for (int i = 0; i < rowCount; ++i) {
                QStringList rowParts, colParts;
                for (const QJsonArray& values : rowValues)
                    rowParts << (i < values.size()
                                     ? values.at(i).toVariant().toString()
                                     : QString());
                for (const QJsonArray& values : colValues)
                    colParts << (i < values.size()
                                     ? values.at(i).toVariant().toString()
                                     : QString());
                const QString rowKey = facetLabel(rowVars, rowParts, labeller);
                const QString colKey = facetLabel(colVars, colParts, labeller);
                rowOf << rowKey; colOf << colKey;
                if (!rowVars.isEmpty() && !rowKeys.contains(rowKey)) rowKeys << rowKey;
                if (!colVars.isEmpty() && !colKeys.contains(colKey)) colKeys << colKey;
            }
            if (rowKeys.isEmpty()) rowKeys << QString();
            if (colKeys.isEmpty()) colKeys << QString();
            if (!facetSpec.value(QStringLiteral("as.table")).toBool(true)) {
                QStringList reversedRows;
                for (int i = rowKeys.size() - 1; i >= 0; --i)
                    reversedRows << rowKeys.at(i);
                rowKeys = reversedRows;
            }

            QStringList orderedKeys;
            QHash<QString, QVector<int>> selections;
            for (const QString& rowKey : rowKeys) {
                for (const QString& colKey : colKeys) {
                    QString label;
                    if (!rowVars.isEmpty() && !colVars.isEmpty())
                        label = rowKey + QStringLiteral(" / ") + colKey;
                    else if (!rowVars.isEmpty()) label = rowKey;
                    else label = colKey;
                    QVector<int> selected;
                    for (int i = 0; i < rowOf.size(); ++i) {
                        if (rowOf[i] != rowKey) continue;
                        if (!colVars.isEmpty() && colOf[i] != colKey) continue;
                        selected << i;
                    }
                    const bool dropFacets =
                        facetSpec.value(QStringLiteral("drop")).toBool(true);
                    if (selected.isEmpty() && dropFacets) continue;
                    orderedKeys << label;
                    selections[label] = selected;
                }
            }
            if (orderedKeys.isEmpty())
                return fail(QStringLiteral("ggnative: facet_grid has no rows"));

            const QString spaceMode =
                facetSpec.value(QStringLiteral("space")).toString().toLower();
            const bool freeSpaceX = spaceMode == QLatin1String("free") ||
                                    spaceMode == QLatin1String("free_x");
            const bool freeSpaceY = spaceMode == QLatin1String("free") ||
                                    spaceMode == QLatin1String("free_y");
            QJsonArray columnWeights, rowWeights;
            if (freeSpaceX || freeSpaceY) {
                const QJsonObject gridAes =
                    spec.value(QStringLiteral("aes")).toObject();
                const QJsonArray xValues = sourceValues(
                    columnName(gridAes, "x"));
                const QJsonArray yValues = sourceValues(
                    columnName(gridAes, "y"));
                for (const QString& colKey : colKeys) {
                    double low = 0.0, high = 0.0;
                    bool first = true;
                    for (int i = 0; i < colOf.size() &&
                                    i < xValues.size(); ++i) {
                        if (colOf[i] != colKey) continue;
                        double value = 0.0;
                        if (!number(xValues.at(i), &value)) continue;
                        if (first) { low = high = value; first = false; }
                        else {
                            low = std::min(low, value);
                            high = std::max(high, value);
                        }
                    }
                    columnWeights.append(first ? 1.0 : std::max(1.0, high - low));
                }
                for (const QString& rowKey : rowKeys) {
                    double low = 0.0, high = 0.0;
                    bool first = true;
                    for (int i = 0; i < rowOf.size() &&
                                    i < yValues.size(); ++i) {
                        if (rowOf[i] != rowKey) continue;
                        double value = 0.0;
                        if (!number(yValues.at(i), &value)) continue;
                        if (first) { low = high = value; first = false; }
                        else {
                            low = std::min(low, value);
                            high = std::max(high, value);
                        }
                    }
                    rowWeights.append(first ? 1.0 : std::max(1.0, high - low));
                }
            }

            QString keyColumn = QStringLiteral("facet");
            while (true) {
                bool collision = false;
                for (const QJsonValue& entry : sourceColumns)
                    if (entry.toObject().value(QStringLiteral("name")).toString() == keyColumn)
                        collision = true;
                if (!collision) break;
                keyColumn += QStringLiteral("_");
            }
            QJsonArray columns;
            QVector<int> order;
            for (const QString& key : orderedKeys)
                order += selections.value(key);
            for (const QJsonValue& entry : sourceColumns) {
                const QJsonObject source = entry.toObject();
                const QJsonArray values = source.value(QStringLiteral("values")).toArray();
                QJsonArray projected;
                for (int index : order)
                    if (index >= 0 && index < values.size())
                        projected.append(values.at(index));
                QJsonObject column = source;
                column[QStringLiteral("values")] = projected;
                columns.append(column);
            }
            QJsonArray keyValues;
            for (const QString& key : orderedKeys)
                for (int i = 0; i < selections.value(key).size(); ++i)
                    keyValues.append(key);
            columns.append(QJsonObject{{"name", keyColumn}, {"type", "string"},
                                       {"values", keyValues}});
            QJsonObject subData{{"kind", "dataframe"}, {"n", order.size()},
                                {"columns", columns}};
            QJsonObject subSpec = spec;
            QJsonObject wrapFacet{
                {QStringLiteral("type"), QStringLiteral("wrap")},
                {QStringLiteral("by"), keyColumn},
                {QStringLiteral("ncol"), colVars.isEmpty() ? 1 : colKeys.size()}};
            for (const char* key : {"drop", "switch", "space",
                                    "strip.position"})
                if (facetSpec.contains(QString::fromLatin1(key)))
                    wrapFacet[QString::fromLatin1(key)] = facetSpec.value(
                        QString::fromLatin1(key));
            if (freeSpaceX && columnWeights.size() == colKeys.size())
                wrapFacet[QStringLiteral("panelWidths")] = columnWeights;
            if (freeSpaceY && rowWeights.size() == rowKeys.size())
                wrapFacet[QStringLiteral("panelHeights")] = rowWeights;
            if (!facetSpec.value(QStringLiteral("drop")).toBool(true)) {
                QJsonArray explicitKeys;
                for (const QString& label : orderedKeys)
                    explicitKeys.append(label);
                wrapFacet[QStringLiteral("keys")] = explicitKeys;
                wrapFacet[QStringLiteral("labeller")] =
                    QStringLiteral("label_value");
            }
            if (facetSpec.contains(QStringLiteral("scales")))
                wrapFacet[QStringLiteral("scales")] =
                    facetSpec.value(QStringLiteral("scales"));
            subSpec[QStringLiteral("facet")] = wrapFacet;
            return paint(painter, subSpec, subData, size, dark, error);
    return true;
}

} // namespace ggnative
